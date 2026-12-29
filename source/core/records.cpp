// SPDX-License-Identifier: GPL-3.0-or-later
#include "records.hpp"

#include "http.hpp"

#include <cmath>
#include <cstdio>
#include <ctime>

namespace yadt {

namespace {

bool isUtf8(const std::string& text)
{
    for (std::size_t i = 0; i < text.size();) {
        const u8 c = text[i];
        const int more = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
        if (more < 0 || text.size() - i <= static_cast<std::size_t>(more))
            return false;
        for (int k = 1; k <= more; k++)
            if ((static_cast<u8>(text[i + k]) & 0xc0) != 0x80)
                return false;
        i += more + 1;
    }
    return true;
}

/// Reads MessagePack (https://github.com/msgpack/msgpack/blob/master/spec.md).
class MessagePack {
public:
    explicit MessagePack(const Bytes& data) : data_(data) {}

    Fields map()
    {
        const u8 type = byte();
        u64 count = 0;
        if ((type & 0xf0) == 0x80)
            count = type & 0xf;
        else if (type == 0xde || type == 0xdf)
            count = number(type == 0xde ? 2 : 4);
        else
            throw Error("This is no MessagePack map");
        Fields fields;
        for (u64 i = 0; i < count; i++) {
            std::string name = key(0);
            fields.emplace_back(std::move(name), value(0));
        }
        return fields;
    }

private:
    const u8* take(u64 size)
    {
        if (size > data_.size() - at_)
            throw Error("The data ends too early");
        const u8* const data = data_.data() + at_;
        at_ += size;
        return data;
    }
    u8 byte() { return *take(1); }
    /// Numbers are big-endian here.
    u64 number(int size)
    {
        const u8* const data = take(size);
        u64 value = 0;
        for (int i = 0; i < size; i++)
            value = value << 8 | data[i];
        return value;
    }
    std::string text(u64 size)
    {
        const u8* const data = take(size);
        std::string text(data, data + size);
        while (!text.empty() && !text.back()) // The console fills some up with zeros.
            text.pop_back();
        return isUtf8(text) ? text : hex(data, size);
    }
    std::string binary(u64 size)
    {
        const u8* const data = take(size);
        return jsonText(lastText_ = hex(data, size));
    }
    static std::string real(double value)
    {
        if (!std::isfinite(value))
            return "null";
        char text[40];
        std::snprintf(text, sizeof(text), "%.9g", value);
        return text;
    }
    std::string list(u64 count, bool names, int depth)
    {
        std::string out = names ? "{" : "[";
        for (u64 i = 0; i < count; i++) {
            out += i ? ", " : "";
            if (names)
                out += jsonText(key(depth)) + ": ";
            out += value(depth);
        }
        return out + (names ? "}" : "]");
    }
    /// JSON's names are always text.
    std::string key(int depth)
    {
        const std::string json = value(depth);
        return json.size() > 1 && json[0] == '"' ? lastText_ : json;
    }

    std::string value(int depth)
    {
        if (depth > 32)
            throw Error("The data is nested too deeply");
        const u8 type = byte();
        const auto asText = [this](u64 size) { return jsonText(lastText_ = text(size)); };
        const auto asNumber = [this](int size) { return std::to_string(number(size)); };
        if (type < 0x80)
            return std::to_string(type);
        if (type < 0x90)
            return list(type & 0xf, true, depth + 1);
        if (type < 0xa0)
            return list(type & 0xf, false, depth + 1);
        if (type < 0xc0)
            return asText(type & 0x1f);
        if (type >= 0xe0)
            return std::to_string(static_cast<std::int8_t>(type));
        switch (type) {
        case 0xc0: return "null";
        case 0xc2: return "false";
        case 0xc3: return "true";
        case 0xc4: return binary(number(1));
        case 0xc5: return binary(number(2));
        case 0xc6: return binary(number(4));
        case 0xc7: return extension(number(1));
        case 0xc8: return extension(number(2));
        case 0xc9: return extension(number(4));
        case 0xca: {
            const u32 bits = static_cast<u32>(number(4));
            float value;
            std::memcpy(&value, &bits, sizeof(value));
            return real(value);
        }
        case 0xcb: {
            const u64 bits = number(8);
            double value;
            std::memcpy(&value, &bits, sizeof(value));
            return real(value);
        }
        case 0xcc: return asNumber(1);
        case 0xcd: return asNumber(2);
        case 0xce: return asNumber(4);
        case 0xcf: return asNumber(8);
        case 0xd0: return std::to_string(static_cast<std::int8_t>(number(1)));
        case 0xd1: return std::to_string(static_cast<std::int16_t>(number(2)));
        case 0xd2: return std::to_string(static_cast<std::int32_t>(number(4)));
        case 0xd3: return std::to_string(static_cast<std::int64_t>(number(8)));
        case 0xd4: return extension(1);
        case 0xd5: return extension(2);
        case 0xd6: return extension(4);
        case 0xd7: return extension(8);
        case 0xd8: return extension(16);
        case 0xd9: return asText(number(1));
        case 0xda: return asText(number(2));
        case 0xdb: return asText(number(4));
        case 0xdc: return list(number(2), false, depth + 1);
        case 0xdd: return list(number(4), false, depth + 1);
        case 0xde: return list(number(2), true, depth + 1);
        case 0xdf: return list(number(4), true, depth + 1);
        default: throw Error("The data has an unknown type"); // Only 0xc1.
        }
    }
    std::string extension(u64 size)
    {
        byte(); // Its type.
        return binary(size);
    }

    const Bytes& data_;
    u64 at_ = 0;
    std::string lastText_;
};

/// The system stores the halves of its IDs in play events the wrong way round.
u64 swapped(const u8* data) { return static_cast<u64>(getLe<u32>(data)) << 32 | getLe<u32>(data + 4); }

} // namespace

std::string dateText(u64 posix)
{
    const std::time_t time = static_cast<std::time_t>(posix);
    std::tm parts = {};
    if (!posix || posix > 253402300799 || !gmtime_r(&time, &parts)) // Until the year 9999.
        return "";
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &parts);
    return text;
}

Fields fieldsOf(const Bytes& data) { return MessagePack(data).map(); }

std::string jsonOf(const Fields& fields)
{
    std::string json = "{\n";
    for (std::size_t i = 0; i < fields.size(); i++)
        json += "  " + jsonText(fields[i].first) + ": " + fields[i].second + (i + 1 < fields.size() ? ",\n" : "\n");
    return json + "}\n";
}

std::string valueOf(const Fields& fields, const std::string& name)
{
    for (const auto& field : fields)
        if (field.first == name) {
            const std::string& value = field.second;
            return value.size() > 1 && value[0] == '"' ? value.substr(1, value.size() - 2) : value;
        }
    return "";
}

std::string csvText(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
        out += c == '"' ? "\"\"" : std::string(1, c);
    return out + "\"";
}

std::string playHistoryTable(const Bytes& events, u64 first, const std::map<u64, std::string>& titles, const std::map<std::string, std::string>& users)
{
    const char* const actions[] = { "Started", "Closed", "In front", "In the background", "In the background", "Closed", "Closed" };
    std::string table = "Number,Time (UTC),Network time (UTC),Event,Title ID,Name,Version,User\n";
    for (std::size_t at = 0; at + PlayEventSize <= events.size(); at += PlayEventSize) {
        const u8* const event = &events[at];
        const u8 kind = event[0x1c];
        std::string what, version, user;
        u64 title = 0;
        if (kind == 0) { // A program.
            title = swapped(event);
            what = event[0xf] < 7 ? actions[event[0xf]] : "Program event " + std::to_string(event[0xf]);
            if (event[0xc] == 1) // It is a game; for others, this is no version.
                version = std::to_string(getLe<u32>(event + 8));
        } else if (kind == 1) { // A user.
            u8 id[16];
            putLe(id, swapped(event));
            putLe(id + 8, swapped(event + 8));
            const auto name = users.find(hex(id, sizeof(id)));
            user = name == users.end() ? hex(id, sizeof(id)) : name->second;
            what = "User event " + std::to_string(event[0x18]);
            if (event[0x18] == 2)
                title = swapped(event + 0x10);
        } else if (kind == 2)
            what = "Power state " + std::to_string(event[0]);
        else if (kind == 3)
            what = "Operation mode " + std::to_string(event[0]);
        else
            what = kind == 4 ? "Beginning of the record" : "Event of type " + std::to_string(kind);
        const auto name = titles.find(title);
        table += std::to_string(first + at / PlayEventSize) + "," + dateText(getLe<u64>(event + 0x20)) + "," + dateText(getLe<u64>(event + 0x28)) + "," + what + ","
            + (title ? titleId(title) : "") + "," + (name == titles.end() ? "" : csvText(name->second)) + "," + version + "," + (user.empty() ? "" : csvText(user)) + "\n";
    }
    return table;
}

} // namespace yadt
