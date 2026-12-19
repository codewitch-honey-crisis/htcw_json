#include "json.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cstring>
#include <string>
#include <vector>

using namespace json;

struct node {
    json_node_type type;
    std::string value;
    bool operator==(const node& rhs) const { return type == rhs.type && value == rhs.value; }
};
static std::ostream& operator<<(std::ostream& os, const node& n) {
    return os << "{" << (int)n.type << ",\"" << n.value << "\"}";
}

template <size_t C>
static std::vector<node> read_all(json_reader_ex<C>& r, int limit = 1000) {
    std::vector<node> result;
    while (limit-- > 0 && r.read()) {
        result.push_back({r.node_type(), r.is_value() || r.node_type() == json_node_type::field ? r.value() : ""});
    }
    REQUIRE(limit > 0);  // no runaway loops
    return result;
}
static json_node_type final_state(const char* text) {
    io::const_buffer_stream s((const uint8_t*)text, strlen(text));
    json_reader_ex<64> r(s);
    read_all(r);
    return r.node_type();
}
static std::vector<node> parse(const char* text) {
    io::const_buffer_stream s((const uint8_t*)text, strlen(text));
    json_reader_ex<64> r(s);
    return read_all(r);
}
// reads to the first value and returns the reader state through out params
struct value_info {
    json_value_type type;
    long long i;
    double d;
    std::string s;
    json_error error;
};
static value_info first_value(const char* text) {
    io::const_buffer_stream s((const uint8_t*)text, strlen(text));
    json_reader_ex<64> r(s);
    while (r.read()) {
        if (r.node_type() == json_node_type::value) {
            return {r.value_type(), r.value_int(), r.value_real(), r.value(), r.error()};
        }
    }
    return {json_value_type::none, 0, 0, "", r.error()};
}

TEST_CASE("basic document") {
    auto nodes = parse("{\"a\": [1, true, null, \"x\"], \"b\": {}}");
    std::vector<node> expected{
        {json_node_type::object, ""},
        {json_node_type::field, "a"},
        {json_node_type::array, ""},
        {json_node_type::value, "1"},
        {json_node_type::value, "true"},
        {json_node_type::value, "null"},
        {json_node_type::value, "x"},
        {json_node_type::end_array, ""},
        {json_node_type::field, "b"},
        {json_node_type::object, ""},
        {json_node_type::end_object, ""},
        {json_node_type::end_object, ""},
    };
    REQUIRE(nodes == expected);
}

TEST_CASE("numbers") {
    SECTION("integer is integer") {
        auto v = first_value("[123]");
        REQUIRE(v.type == json_value_type::integer);
        REQUIRE(v.i == 123);
    }
    SECTION("negative") {
        auto v = first_value("[-42]");
        REQUIRE(v.type == json_value_type::integer);
        REQUIRE(v.i == -42);
    }
    SECTION("fraction") {
        auto v = first_value("[3.25]");
        REQUIRE(v.type == json_value_type::real);
        REQUIRE(v.d == Catch::Approx(3.25));
    }
    SECTION("exponent") {
        auto v = first_value("[1e3]");
        REQUIRE(v.type == json_value_type::real);
        REQUIRE(v.d == Catch::Approx(1000.0));
    }
    SECTION("negative exponent") {
        auto v = first_value("[25e-1]");
        REQUIRE(v.error == json_error::none);
        REQUIRE(v.type == json_value_type::real);
        REQUIRE(v.d == Catch::Approx(2.5));
        REQUIRE(v.s == "25e-1");
    }
    SECTION("explicit positive exponent") {
        auto v = first_value("[-1.5E+2]");
        REQUIRE(v.error == json_error::none);
        REQUIRE(v.d == Catch::Approx(-150.0));
        REQUIRE(v.s == "-1.5E+2");
    }
}

TEST_CASE("strings") {
    SECTION("escapes") {
        auto v = first_value("[\"a\\n\\t\\\"\\\\\\/b\"]");
        REQUIRE(v.s == "a\n\t\"\\/b");
    }
    SECTION("unicode escape followed by more text") {
        auto v = first_value("[\"\\u00e9t\\u00E9\"]");
        REQUIRE(v.error == json_error::none);
        REQUIRE(v.s == "\xC3\xA9t\xC3\xA9");
    }
    SECTION("surrogate pair escape") {
        auto v = first_value("[\"\\ud83d\\ude00!\"]");
        REQUIRE(v.error == json_error::none);
        REQUIRE(v.s == "\xF0\x9F\x98\x80!");
    }
    SECTION("raw strings keep escapes") {
        const char* text = "[\"\\u00e9\\n\"]";
        io::const_buffer_stream s((const uint8_t*)text, strlen(text));
        json_reader_ex<64> r(s);
        r.raw_strings(true);
        r.read();
        r.read();
        REQUIRE(std::string(r.value()) == "\"\\u00e9\\n\"");
    }
    SECTION("unterminated") {
        auto v = first_value("[\"abc");
        REQUIRE(v.error == json_error::unterminated_string);
    }
}

TEST_CASE("long strings split into parts without losing whitespace") {
    // long runs of spaces guarantee chunk boundaries land on whitespace
    std::string body = "a" + std::string(150, ' ') + "b" + std::string(70, ' ') + "c";
    std::string text = "[\"" + body + "\"]";
    io::const_buffer_stream s((const uint8_t*)text.c_str(), text.size());
    json_reader_ex<64> r(s);
    std::string assembled;
    REQUIRE(r.read());  // array
    while (r.read() && r.is_value()) {
        assembled += r.value();
        if (r.node_type() == json_node_type::end_value_part) break;
    }
    REQUIRE(assembled == body);
}

TEST_CASE("errors") {
    SECTION("illegal character is an error") {
        REQUIRE(final_state("[1 @]") == json_node_type::error);
        REQUIRE(final_state("{\"a\":1,}") == json_node_type::error);
        REQUIRE(final_state("[1]") == json_node_type::end_document);
    }
    SECTION("trailing whitespace is fine") {
        const char* text = "{\"a\":1}  \n";
        io::const_buffer_stream s((const uint8_t*)text, strlen(text));
        json_reader_ex<64> r(s);
        read_all(r);
        REQUIRE(r.error() == json_error::none);
        REQUIRE(r.node_type() == json_node_type::end_document);
    }
}

TEST_CASE("encodings") {
    const char* utf8 = "{\"\xC3\xA9\": \"\xE2\x82\xAC\xF0\x9F\x98\x80\"}";
    std::vector<node> expected{
        {json_node_type::object, ""},
        {json_node_type::field, "\xC3\xA9"},
        {json_node_type::value, "\xE2\x82\xAC\xF0\x9F\x98\x80"},
        {json_node_type::end_object, ""},
    };
    REQUIRE(parse(utf8) == expected);
    uint8_t buf[128];
    const io::text_encoder* encs[] = {&io::text_encoding::utf16le, &io::text_encoding::utf16be};
    for (auto enc : encs) {
        INFO(enc->name());
        size_t in_len = strlen(utf8), out_len = sizeof(buf);
        REQUIRE(io::text_encoding::convert(io::text_encoding::utf8, utf8, &in_len, *enc, buf, &out_len) == io::text_result::success);
        io::const_buffer_stream s(buf, out_len);
        json_reader_ex<64> r(s, *enc);
        REQUIRE(&r.encoding() == enc);
        REQUIRE(read_all(r) == expected);
    }
    SECTION("latin1 via set()") {
        const char* latin1 = "[\"caf\xE9\"]";
        io::const_buffer_stream s((const uint8_t*)latin1, strlen(latin1));
        json_reader_ex<64> r;
        r.set(s, io::text_encoding::latin1);
        r.read();
        r.read();
        REQUIRE(std::string(r.value()) == "caf\xC3\xA9");
    }
}

TEST_CASE("set() resets and move works") {
    io::const_buffer_stream s1((const uint8_t*)"[1]", 3);
    json_reader_ex<64> r(s1);
    read_all(r);
    io::const_buffer_stream s2((const uint8_t*)"[-2.5]", 6);
    r.set(s2);
    REQUIRE(r.read());
    REQUIRE(r.read());
    REQUIRE(r.value_real() == Catch::Approx(-2.5));
    json_reader_ex<64> moved(static_cast<json_reader_ex<64>&&>(r));
    REQUIRE(moved.value_real() == Catch::Approx(-2.5));
    REQUIRE(moved.value_type() == json_value_type::real);
    REQUIRE(moved.read());
    REQUIRE(moved.node_type() == json_node_type::end_array);
}

TEST_CASE("unterminated containers") {
    const char* inputs[] = {"[1", "{\"a\":1", "[[1]", "{\"a\":[1]"};
    for (const char* in : inputs) {
        INFO(in);
        io::const_buffer_stream s((const uint8_t*)in, strlen(in));
        json_reader_ex<64> r(s);
        read_all(r);
        REQUIRE(r.node_type() == json_node_type::error);
    }
    REQUIRE(final_state("[1]]") == json_node_type::error);
}

TEST_CASE("field name longer than the capture buffer") {
    std::string text = "{\"a\":1,\"" + std::string(100, 'x') + "\":2}";
    io::const_buffer_stream s((const uint8_t*)text.c_str(), text.size());
    json_reader_ex<64> r(s);
    read_all(r);
    REQUIRE(r.error() == json_error::field_too_long);
}

struct located {
    json_node_type type;
    unsigned long line;
    unsigned long column;
    bool operator==(const located& rhs) const { return type == rhs.type && line == rhs.line && column == rhs.column; }
};
static std::ostream& operator<<(std::ostream& os, const located& n) {
    return os << "{" << (int)n.type << "," << n.line << ":" << n.column << "}";
}
template <size_t C>
static std::vector<located> locations(json_reader_ex<C>& r) {
    std::vector<located> result;
    while (r.read()) {
        result.push_back({r.node_type(), r.location().line, r.location().column});
    }
    result.push_back({r.node_type(), r.location().line, r.location().column});
    return result;
}

TEST_CASE("node locations") {
    SECTION("each node starts where its text starts") {
        const char* text =
            "{\r\n"
            "\t\"a\" : [ 1, -2.5,\n"
            "\t\ttrue ],\r"
            "  \"b\":\"x\"\n"
            "}\n";
        io::const_buffer_stream s((const uint8_t*)text, strlen(text));
        json_reader_ex<64> r(s);
        auto v = locations(r);
        std::vector<located> expected{
            {json_node_type::object, 1, 1},
            {json_node_type::field, 2, 5},  // tab to column 5
            {json_node_type::array, 2, 11},
            {json_node_type::value, 2, 13},
            {json_node_type::value, 2, 16},
            {json_node_type::value, 3, 9},  // two tabs
            {json_node_type::end_array, 3, 14},
            {json_node_type::field, 4, 3},  // a lone \r ended line 3
            {json_node_type::value, 4, 7},
            {json_node_type::end_object, 5, 1},
            {json_node_type::end_document, 6, 1},
        };
        REQUIRE(v == expected);
        REQUIRE(r.location().byte_position == strlen(text));
    }
    SECTION("value parts are stamped with the start of each part") {
        std::string body(70, 'x');
        std::string text = "[\n  \"" + body + "\"]";
        io::const_buffer_stream s((const uint8_t*)text.c_str(), text.size());
        json_reader_ex<64> r(s);
        r.read();
        REQUIRE(r.read());
        REQUIRE(r.node_type() == json_node_type::value_part);
        REQUIRE(r.location().line == 2);
        REQUIRE(r.location().column == 3);  // the opening quote
        const size_t first = strlen(r.value());
        REQUIRE(r.read());
        REQUIRE(r.node_type() == json_node_type::end_value_part);
        REQUIRE(r.location().line == 2);
        REQUIRE(r.location().column == 4 + first);  // first char of this part
        REQUIRE(r.location().position == 5 + first);
    }
    SECTION("errors report where the reader stopped") {
        const char* text = "[1,\n  @]";
        io::const_buffer_stream s((const uint8_t*)text, strlen(text));
        json_reader_ex<64> r(s);
        locations(r);
        REQUIRE(r.node_type() == json_node_type::error);
        REQUIRE(r.location().line == 2);
        REQUIRE(r.location().column == 3);
    }
    SECTION("utf16 byte positions") {
        const uint8_t le[] = {'[', 0, ' ', 0, '1', 0, ']', 0};
        io::const_buffer_stream s(le, sizeof(le));
        json_reader_ex<64> r(s, io::text_encoding::utf16le);
        r.read();
        r.read();
        REQUIRE(r.location().column == 3);
        REQUIRE(r.location().byte_position == 4);
    }
}
