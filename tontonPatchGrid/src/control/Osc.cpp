#include "control/Osc.h"

#include <cstring>

namespace up {

namespace {

// Chaîne OSC : terminée par un zéro, complétée à un multiple de 4 octets.
bool readString(const uint8_t* data, size_t size, size_t& pos, std::string& out) {
    const auto* start = data + pos;
    const auto* end   = static_cast<const uint8_t*>(std::memchr(start, 0, size - pos));
    if (end == nullptr)
        return false;
    out.assign(reinterpret_cast<const char*>(start), static_cast<size_t>(end - start));
    pos = ((static_cast<size_t>(end - data) + 1) + 3) & ~size_t{3};
    return pos <= size;
}

bool readInt(const uint8_t* data, size_t size, size_t& pos, uint32_t& out) {
    if (pos + 4 > size)
        return false;
    out = (uint32_t{data[pos]} << 24) | (uint32_t{data[pos + 1]} << 16) | (uint32_t{data[pos + 2]} << 8)
          | uint32_t{data[pos + 3]};
    pos += 4;
    return true;
}

void writeString(std::vector<uint8_t>& out, const std::string& s) {
    out.insert(out.end(), s.begin(), s.end());
    out.push_back(0);
    while (out.size() % 4 != 0)
        out.push_back(0);
}

void writeInt(std::vector<uint8_t>& out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<uint8_t>(v >> shift));
}

} // namespace

std::optional<OscMessage> parseOsc(const uint8_t* data, size_t size) {
    if (data == nullptr || size < 4 || size % 4 != 0 || data[0] != '/')
        return std::nullopt;
    OscMessage message;
    size_t     pos = 0;
    std::string tags;
    if (! readString(data, size, pos, message.address))
        return std::nullopt;
    // Sans étiquettes de type (ancien OSC) : message sans argument.
    if (pos == size)
        return message;
    if (! readString(data, size, pos, tags) || tags.empty() || tags[0] != ',')
        return std::nullopt;
    for (size_t i = 1; i < tags.size(); ++i) {
        switch (tags[i]) {
        case 'i': {
            uint32_t v = 0;
            if (! readInt(data, size, pos, v))
                return std::nullopt;
            message.args.emplace_back(static_cast<int32_t>(v));
            break;
        }
        case 'f': {
            uint32_t v = 0;
            if (! readInt(data, size, pos, v))
                return std::nullopt;
            float f = 0.0f;
            std::memcpy(&f, &v, sizeof f);
            message.args.emplace_back(f);
            break;
        }
        case 's': {
            std::string s;
            if (pos >= size || ! readString(data, size, pos, s))
                return std::nullopt;
            message.args.emplace_back(std::move(s));
            break;
        }
        default:
            return std::nullopt;
        }
    }
    return message;
}

std::vector<uint8_t> encodeOsc(const OscMessage& message) {
    std::vector<uint8_t> out;
    writeString(out, message.address);
    std::string tags = ",";
    for (const auto& arg : message.args)
        tags += std::holds_alternative<int32_t>(arg) ? 'i' : std::holds_alternative<float>(arg) ? 'f' : 's';
    writeString(out, tags);
    for (const auto& arg : message.args) {
        if (const auto* i = std::get_if<int32_t>(&arg)) {
            writeInt(out, static_cast<uint32_t>(*i));
        } else if (const auto* f = std::get_if<float>(&arg)) {
            uint32_t v = 0;
            std::memcpy(&v, f, sizeof v);
            writeInt(out, v);
        } else {
            writeString(out, std::get<std::string>(arg));
        }
    }
    return out;
}

} // namespace up
