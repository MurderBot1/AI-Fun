#include "raytracer/json.h"

#include <doctest/doctest.h>
#include <limits>

using namespace rt;

namespace {
bool parses(const std::string& text, Json* out = nullptr) {
    Json j;
    std::string err;
    const bool ok = Json::parse(text, j, err);
    if (out)
        *out = j;
    if (!ok)
        CHECK_FALSE(err.empty());
    return ok;
}
} // namespace

TEST_CASE("JSON parses every value type") {
    Json j;
    REQUIRE(parses("{\"a\": [1, -2.5e2, true, false, null, \"x\\n\\u00e9\\ud83d\\ude00\"], \"b\": "
                   "{\"c\": {}} }",
                   &j));
    REQUIRE(j.isObject());
    const Json& a = j.get("a");
    REQUIRE(a.size() == 6);
    CHECK(a.at(0).asNumber() == 1.0);
    CHECK(a.at(1).asNumber() == -250.0);
    CHECK(a.at(2).asBool() == true);
    CHECK(a.at(3).isBool());
    CHECK(a.at(4).isNull());
    CHECK(a.at(5).asString() == "x\n\xC3\xA9\xF0\x9F\x98\x80"); // é and an emoji as UTF-8
    CHECK(j.get("b").get("c").isObject());
    CHECK(j.get("missing").isNull());
    CHECK(j.get("a").get("nope").isNull()); // wrong-type access is safe
    CHECK(a.at(99).isNull());
    CHECK(parses("  42  "));
    CHECK(parses("\"s\""));
    CHECK(parses("[]"));
}

TEST_CASE("JSON rejects malformed documents with a location") {
    const char* bad[] = {"",          "{",          "[1,]",        "{\"a\":}",    "{\"a\" 1}",
                         "{a:1}",     "[1 2]",      "01",          "1.",          ".5",
                         "-",         "1e",         "tru",         "nul",         "\"abc",
                         "\"a\\qb\"", "\"\\u12\"",  "\"\\ud800\"", "\"\\udc00\"", "\"a\tb\"",
                         "[1] x",     "{\"a\":1,}", "1e999",       "[",           "{\"a\":[}"};
    for (const char* text : bad) {
        INFO("input: " << text);
        CHECK_FALSE(parses(text));
    }
    Json j;
    std::string err;
    REQUIRE_FALSE(Json::parse("{\n  \"a\": 1,\n  \"b\": ?\n}", j, err));
    CHECK(err.find("line 3") != std::string::npos);
}

TEST_CASE("JSON limits nesting depth instead of overflowing the stack") {
    std::string deep(100000, '[');
    CHECK_FALSE(parses(deep));
    std::string ok = std::string(60, '[') + std::string(60, ']');
    CHECK(parses(ok));
    std::string tooDeep = std::string(70, '[') + std::string(70, ']');
    CHECK_FALSE(parses(tooDeep));
}

TEST_CASE("JSON dump round-trips, escapes, and is stable") {
    Json o = Json::object();
    o.set("name", "a \"quoted\"\n\ttab \\ \x01");
    o.set("n", 0.1);
    o.set("big", 123456789.0);
    o.set("neg", -3);
    Json arr = Json::array();
    arr.push(1.5);
    arr.push(true);
    arr.push(Json());
    arr.push(Json::object());
    arr.push(Json::array());
    o.set("arr", arr);
    o.set("inf", std::numeric_limits<double>::infinity()); // not representable: written as null

    for (bool pretty : {true, false}) {
        const std::string text = o.dump(pretty);
        Json back;
        REQUIRE(parses(text, &back));
        CHECK(back.get("name").asString() == o.get("name").asString());
        CHECK(back.get("n").asNumber() == 0.1);
        CHECK(back.get("big").asNumber() == 123456789.0);
        CHECK(back.get("neg").asNumber() == -3.0);
        CHECK(back.get("arr").size() == 5);
        CHECK(back.get("inf").isNull());
        CHECK(back.dump(pretty) == text); // dump -> parse -> dump is a fixed point
    }
    // Keys come out sorted, so identical content always serialises identically.
    Json a = Json::object(), b = Json::object();
    a.set("x", 1);
    a.set("y", 2);
    b.set("y", 2);
    b.set("x", 1);
    CHECK(a.dump() == b.dump());
}

TEST_CASE("JSON repeated keys keep the last value; floats survive a text round trip") {
    Json j;
    REQUIRE(parses("{\"k\": 1, \"k\": 2}", &j));
    CHECK(j.get("k").asNumber() == 2.0);
    for (float f : {0.1f, 1.0f / 3.0f, 12345.678f, 1e-7f, 3.4e38f}) {
        Json n(static_cast<double>(f));
        Json back;
        REQUIRE(parses(n.dump(), &back));
        CHECK(static_cast<float>(back.asNumber()) == f);
    }
}
