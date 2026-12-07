#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "textstream/Accumulator.hpp"

#include <string>
#include <vector>

using f1_pulse::textstream::Accumulator;

// Accumulator stores a reference to the stop sequences: every test keeps them
// in a local vector that outlives the Accumulator.

TEST_CASE("no stop sequences: split Cyrillic character is held until complete")
{
    const std::vector<std::string> stops;
    Accumulator acc(stops);

    const auto first = acc.push("\xD1");
    CHECK(first.ready.empty());
    CHECK_FALSE(first.stop_hit);

    const auto second = acc.push("\x8F");
    CHECK(second.ready == "\xD1\x8F"); // U+044F CYRILLIC SMALL LETTER YA
    CHECK_FALSE(second.stop_hit);
}

TEST_CASE("empty token returns empty ready and no stop")
{
    const std::vector<std::string> stops{"STOP"};
    Accumulator acc(stops);

    const auto result = acc.push("");
    CHECK(result.ready.empty());
    CHECK_FALSE(result.stop_hit);
}

TEST_CASE("stop sequence fully inside one token")
{
    const std::vector<std::string> stops{"STOP"};
    Accumulator acc(stops);

    const auto result = acc.push("Hello STOP world");
    CHECK(result.ready == "Hello ");
    CHECK(result.stop_hit);
}

TEST_CASE("stop sequence split across two tokens is detected and does not leak")
{
    const std::vector<std::string> stops{"</s>"};
    Accumulator acc(stops);

    const auto first = acc.push("abc</");
    CHECK_FALSE(first.stop_hit);
    CHECK(first.ready.find('<') == std::string::npos);

    const auto second = acc.push("s>xyz");
    CHECK(second.stop_hit);

    const std::string delivered = first.ready + second.ready;
    CHECK(delivered == "abc");
}

TEST_CASE("tail that looks like a stop prefix is held back, then returned by flush")
{
    const std::vector<std::string> stops{"END"};
    Accumulator acc(stops);

    const auto result = acc.push("hello EN");
    CHECK(result.ready == "hello ");
    CHECK_FALSE(result.stop_hit);

    CHECK(acc.flush() == "EN");
}

TEST_CASE("flush after a caught stop returns an empty string")
{
    const std::vector<std::string> stops{"STOP"};
    Accumulator acc(stops);

    const auto result = acc.push("before STOP after");
    REQUIRE(result.stop_hit);

    CHECK(acc.flush().empty());
}

TEST_CASE("push after flush returns empty ready and no stop")
{
    const std::vector<std::string> stops{"STOP"};
    Accumulator acc(stops);

    const auto pushed = acc.push("abc");
    CHECK_FALSE(pushed.stop_hit);
    (void)acc.flush();

    const auto result = acc.push("more text STOP");
    CHECK(result.ready.empty());
    CHECK_FALSE(result.stop_hit);
}

TEST_CASE("B04 three- and four-byte UTF-8 code points are held until complete")
{
    const std::vector<std::string> stops;
    Accumulator acc(stops);

    const auto first = acc.push("\xE2");
    CHECK(first.ready.empty());
    CHECK_FALSE(first.stop_hit);

    const auto second = acc.push("\x82");
    CHECK(second.ready.empty());
    CHECK_FALSE(second.stop_hit);

    const auto third = acc.push("\xAC\xF0\x9F");
    CHECK(third.ready == "\xE2\x82\xAC"); // U+20AC EURO SIGN
    CHECK_FALSE(third.stop_hit);

    const auto fourth = acc.push("\x8F");
    CHECK(fourth.ready.empty());
    CHECK_FALSE(fourth.stop_hit);

    const auto last = acc.push("\x81");
    CHECK(last.ready == "\xF0\x9F\x8F\x81"); // U+1F3C1 CHEQUERED FLAG
    CHECK_FALSE(last.stop_hit);
}

TEST_CASE("B05 the earliest stop wins when a multibyte stop crosses pushes")
{
    const std::vector<std::string> stops{"END", "\xE2\x82\xACSTOP"};
    Accumulator acc(stops);

    const auto first = acc.push("before \xE2\x82");
    CHECK_FALSE(first.stop_hit);

    const auto second = acc.push("\xACSTOP hidden END trailing");
    CHECK(second.stop_hit);
    CHECK(first.ready + second.ready == "before ");
    CHECK(acc.flush().empty());
}

TEST_CASE("B06 flush emits complete buffered text and drops an incomplete UTF-8 tail")
{
    const std::vector<std::string> stops{"END"};
    Accumulator acc(stops);

    const auto first = acc.push("hello EN\xF0\x9F\x8F");
    CHECK(first.ready == "hello ");
    CHECK_FALSE(first.stop_hit);
    CHECK(acc.flush() == "EN");
    CHECK(acc.flush().empty());

    const auto later = acc.push("\x81more text END");
    CHECK(later.ready.empty());
    CHECK_FALSE(later.stop_hit);
}
