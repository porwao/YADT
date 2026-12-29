// SPDX-License-Identifier: GPL-3.0-or-later
//
// The readers for the console's error reports and play history.
#include "../source/core/records.hpp"

#include <cstdio>

using namespace yadt;

static int failed = 0;
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

static void add(Bytes& out, const std::string& text) { out.insert(out.end(), text.begin(), text.end()); }
/// A map with one field "a" that has this value.
static std::string value(const std::string& hexDigits)
{
    const Bytes data = unhex("81a161" + hexDigits);
    return fieldsOf(data).at(0).second;
}
static bool refused(const Bytes& data)
{
    try {
        fieldsOf(data);
        return false;
    } catch (const Error&) {
        return true;
    }
}

static void messagePack()
{
    // Values from the format's description.
    CHECK(value("05") == "5" && value("ff") == "-1" && value("e0") == "-32");
    CHECK(value("c0") == "null" && value("c2") == "false" && value("c3") == "true");
    CHECK(value("ccff") == "255" && value("cd0100") == "256" && value("ce00010000") == "65536" && value("cfffffffffffffffff") == "18446744073709551615");
    CHECK(value("d080") == "-128" && value("d1ff00") == "-256" && value("d2ffff0000") == "-65536" && value("d3ffffffff00000000") == "-4294967296");
    CHECK(value("ca3fc00000") == "1.5" && value("cbbff8000000000000") == "-1.5" && value("ca7f800000") == "null");
    CHECK(value("a3616263") == "\"abc\"" && value("d903616263") == "\"abc\"" && value("da0003616263") == "\"abc\"" && value("db00000003616263") == "\"abc\"");
    CHECK(value("a5616200" "0000") == "\"ab\""); // Filled up with zeros.
    CHECK(value("a2ff41") == "\"ff41\"");         // No text at all.
    CHECK(value("a322410a") == "\"\\\"A\\u000a\"");
    CHECK(value("c402beef") == "\"beef\"" && value("c50002beef") == "\"beef\"" && value("c600000002beef") == "\"beef\"");
    CHECK(value("d4010a") == "\"0a\"" && value("c70201beef") == "\"beef\"" && value("d80100112233445566778899aabbccddeeff") == "\"00112233445566778899aabbccddeeff\"");
    CHECK(value("93010203") == "[1, 2, 3]" && value("dc000101") == "[1]" && value("dd0000000101") == "[1]" && value("90") == "[]");
    CHECK(value("82a16201a16392c0c3") == "{\"b\": 1, \"c\": [null, true]}" && value("de00010203") == "{\"2\": 3}" && value("81c401aa01") == "{\"aa\": 1}");

    // Like a report: a map with 16 bits for its length.
    Bytes report = unhex("de0002a9");
    add(report, "ErrorCode");
    report.push_back(0xa9);
    add(report, "2002-0001");
    report.push_back(0xa9);
    add(report, "AbortFlag");
    report.push_back(0xc3);
    const Fields fields = fieldsOf(report);
    CHECK(valueOf(fields, "ErrorCode") == "2002-0001" && valueOf(fields, "AbortFlag") == "true" && valueOf(fields, "Other").empty());
    CHECK(jsonOf(fields) == "{\n  \"ErrorCode\": \"2002-0001\",\n  \"AbortFlag\": true\n}\n");

    // Damaged ones are refused, wherever they break off.
    for (std::size_t size = 0; size < report.size(); size++)
        CHECK(refused(Bytes(report.begin(), report.begin() + size)));
    CHECK(refused(unhex("93010203")) && refused(unhex("81a161c1")) && refused(unhex("dfffffffff01")) && refused(unhex("81a161dbffffffff")) && refused(unhex("81a161ddffffffff01")));
    Bytes deep = unhex("81a161");
    deep.insert(deep.end(), 100000, 0x91);
    CHECK(refused(deep));
}

static Bytes event(u8 kind, u64 time)
{
    Bytes data(PlayEventSize);
    data[0x1c] = kind;
    putLe(&data[0x20], time);
    return data;
}
static void putSwapped(Bytes& event, std::size_t at, u64 value)
{
    putLe(&event[at], static_cast<u32>(value >> 32));
    putLe(&event[at + 4], static_cast<u32>(value));
}

static void history()
{
    CHECK(dateText(0).empty() && dateText(1798520677) == "2026-12-29 05:04:37" && dateText(~0ULL).empty());
    CHECK(csvText("a \"b\", c") == "\"a \"\"b\"\", c\"");

    Bytes start = event(0, 1798520677), closed = event(0, 1798520678), system = event(0, 0), user = event(1, 1), unnamed = event(1, 1), power = event(2, 1), mode = event(3, 1),
          first = event(4, 1), other = event(9, 1);
    putSwapped(start, 0, 0x0400123412340000);
    putLe<u32>(&start[8], 65536);
    start[0xc] = 1;
    putLe<u64>(&start[0x28], 1798520680);
    closed = start;
    closed[0xf] = 1;
    putSwapped(system, 0, 0x0100000000001000);
    putLe<u32>(&system[8], 77); // No version, because it is no game.
    system[0xc] = 2;
    system[0xf] = 42;
    putSwapped(user, 0, 0x1122334455667788);
    putSwapped(user, 8, 0x99aabbccddeeff00);
    user[0x18] = 2;
    putSwapped(user, 0x10, 0x0400123412340000);
    unnamed[0] = 1;
    power[0] = 3;
    mode[0] = 1;
    Bytes all;
    for (const auto* one : { &start, &closed, &system, &user, &unnamed, &power, &mode, &first, &other })
        all.insert(all.end(), one->begin(), one->end());
    all.push_back(0); // Too short for another one.
    const std::string table = playHistoryTable(all, 100, { { 0x0400123412340000, "Farm, Life" } }, { { "887766554433221100ffeeddccbbaa99", "Ann" } });
    CHECK(table == "Number,Time (UTC),Network time (UTC),Event,Title ID,Name,Version,User\n"
                   "100,2026-12-29 05:04:37,2026-12-29 05:04:40,Started,0400123412340000,\"Farm, Life\",65536,\n"
                   "101,2026-12-29 05:04:37,2026-12-29 05:04:40,Closed,0400123412340000,\"Farm, Life\",65536,\n"
                   "102,,,Program event 42,0100000000001000,,,\n"
                   "103,1970-01-01 00:00:01,,User event 2,0400123412340000,\"Farm, Life\",,\"Ann\"\n"
                   "104,1970-01-01 00:00:01,,User event 0,,,,\"00000000010000000000000000000000\"\n"
                   "105,1970-01-01 00:00:01,,Power state 3,,,,\n"
                   "106,1970-01-01 00:00:01,,Operation mode 1,,,,\n"
                   "107,1970-01-01 00:00:01,,Beginning of the record,,,,\n"
                   "108,1970-01-01 00:00:01,,Event of type 9,,,,\n");
    if (failed)
        std::printf("%s", table.c_str());
}

int main()
{
    messagePack();
    history();
    std::printf("%s\n", failed ? "Some checks failed" : "Records: all good");
    return failed != 0;
}
