#include "tdur/launcher/update_patch.hpp"
#include "tdur/launcher/platform.hpp"

#include <algorithm>
#include <array>
#include <fstream>

namespace tdur::launcher::disc {
namespace {
constexpr auto update_size = UpdatePatch::file_size;
constexpr std::string_view update_sha256 =
    "47b6ddbfa7f3d51c9598ce2fe57153ae1517d4c0b3e042ad0da1086c97be0b2a";

// Offsets read from the update once, checked against the 1.66 A files.
constexpr PatchFile files[] = {
    {"testdriveunlimited.exe", 155490, 9029731},
    {"euro\\bnk\\bnk1.map", 9185225, 60324},
    {"euro\\bnk\\database\\cameras.bin", 9245553, 87973},
    {"euro\\bnk\\database\\db.bnk", 9333530, 575286},
    {"euro\\bnk\\database\\db_ch.bnk", 9908820, 99116},
    {"euro\\bnk\\database\\db_fr.bnk", 10007940, 106854},
    {"euro\\bnk\\database\\db_ge.bnk", 10114798, 108228},
    {"euro\\bnk\\database\\db_it.bnk", 10223030, 105736},
    {"euro\\bnk\\database\\db_ja.bnk", 10328770, 99613},
    {"euro\\bnk\\database\\db_ko.bnk", 10428387, 100771},
    {"euro\\bnk\\database\\db_sp.bnk", 10529162, 105520},
    {"euro\\bnk\\database\\db_us.bnk", 10634686, 103470},
    {"euro\\bnk\\database\\ikoffsetdb.bin", 10738160, 15562},
    {"euro\\bnk\\frontend\\hires\\gauges.bnk", 10753726, 126248},
    {"euro\\bnk\\frontend\\hires\\gauges\\rs4.bnk", 10879978, 112857},
    {"euro\\bnk\\frontend\\hires\\gauges\\skygtr.bnk", 10992839, 98966},
    {"euro\\bnk\\frontend\\lowres\\gauges.bnk", 11091809, 110761},
    {"euro\\bnk\\frontend\\lowres\\gauges\\rs4.bnk", 11202574, 17888},
    {"euro\\bnk\\frontend\\lowres\\gauges\\skygtr.bnk", 11220466, 16783},
    {"euro\\bnk\\sound\\vehicules\\rs4_audio.bnk", 11237253, 298707},
    {"euro\\bnk\\sound\\vehicules\\skygtr_audio.bnk", 11535964, 149864},
    {"euro\\bnk\\vehicules\\rs4.bnk", 11685832, 912323},
    {"euro\\bnk\\vehicules\\rs4_i.bnk", 12598159, 1938368},
    {"euro\\bnk\\vehicules\\skygtr.bnk", 14536531, 526759},
    {"euro\\bnk\\vehicules\\skygtr_i.bnk", 15063294, 1707954},
    {"euro\\bnk\\vehicules\\rim\\audi\\rs4_1_f_01.bnk", 16771252, 200861},
    {"euro\\bnk\\vehicules\\rim\\audi\\rs4_1_f_02.bnk", 16972117, 184153},
    {"euro\\bnk\\vehicules\\rim\\nissan\\skygtr_f_01.bnk", 17156274, 163625}};

const PatchFile* find(std::string_view path) {
    const auto found = std::ranges::find(files, path, &PatchFile::path);
    return found == std::end(files) ? nullptr : &*found;
}

struct Bits {
    std::span<const std::uint8_t> in;
    std::size_t at = 0;
    unsigned hold = 0, have = 0;
    bool failed = false;

    unsigned take(unsigned n) {
        while (have < n) {
            if (at == in.size()) {
                failed = true;
                return 0;
            }
            hold |= static_cast<unsigned>(in[at++]) << have;
            have += 8;
        }
        const auto value = hold & ((1u << n) - 1);
        hold >>= n;
        have -= n;
        return value;
    }
};

struct Huffman {
    std::array<std::uint16_t, 16> count{};
    std::array<std::uint16_t, 288> symbol{};

    bool build(std::span<const std::uint8_t> lengths) {
        count.fill(0);
        for (const auto length : lengths)
            ++count[length];
        int left = 1;
        for (unsigned i = 1; i < 16; ++i) {
            left = left * 2 - count[i];
            if (left < 0)
                return false;
        }
        std::array<std::uint16_t, 16> next{};
        for (unsigned i = 1; i < 15; ++i)
            next[i + 1] = static_cast<std::uint16_t>(next[i] + count[i]);
        for (std::size_t i = 0; i < lengths.size(); ++i)
            if (lengths[i])
                symbol[next[lengths[i]]++] = static_cast<std::uint16_t>(i);
        return true;
    }
    // 288 when no code matches.
    unsigned read(Bits& bits) const {
        int code = 0, first = 0, index = 0;
        for (unsigned length = 1; length < 16; ++length) {
            code |= static_cast<int>(bits.take(1));
            if (bits.failed)
                return 288;
            const int n = count[length];
            if (code - n < first)
                return symbol[static_cast<std::size_t>(index + code - first)];
            index += n;
            first = (first + n) * 2;
            code *= 2;
        }
        return 288;
    }
};

bool dynamic_tables(Bits& bits, Huffman& literals, Huffman& distances) {
    constexpr std::array<std::uint8_t, 19> order{
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const auto nlit = bits.take(5) + 257, ndist = bits.take(5) + 1;
    const auto ncode = bits.take(4) + 4;
    if (bits.failed || nlit > 286 || ndist > 30)
        return false;
    std::array<std::uint8_t, 320> lengths{};
    for (unsigned i = 0; i < ncode; ++i)
        lengths[order[i]] = static_cast<std::uint8_t>(bits.take(3));
    Huffman codes;
    if (bits.failed || !codes.build(std::span(lengths).first(19)))
        return false;
    lengths.fill(0);
    for (unsigned i = 0; i < nlit + ndist;) {
        const auto symbol = codes.read(bits);
        if (symbol > 18)
            return false;
        if (symbol < 16) {
            lengths[i++] = static_cast<std::uint8_t>(symbol);
            continue;
        }
        if (symbol == 16 && !i)
            return false;
        const std::uint8_t value = symbol == 16 ? lengths[i - 1] : 0;
        const auto repeat = symbol == 16   ? 3 + bits.take(2)
                            : symbol == 17 ? 3 + bits.take(3)
                                           : 11 + bits.take(7);
        if (bits.failed || i + repeat > nlit + ndist)
            return false;
        std::fill_n(lengths.begin() + i, repeat, value);
        i += repeat;
    }
    return literals.build(std::span(lengths).first(nlit)) &&
           distances.build(std::span(lengths).subspan(nlit, ndist));
}

bool fixed_tables(Huffman& literals, Huffman& distances) {
    std::array<std::uint8_t, 288> lengths{};
    for (unsigned i = 0; i < 288; ++i)
        lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    if (!literals.build(lengths))
        return false;
    lengths.fill(5);
    return distances.build(std::span(lengths).first(30));
}

bool compressed(Bits& bits, const Huffman& literals, const Huffman& distances,
                std::size_t size, std::vector<std::uint8_t>& out) {
    constexpr std::array<std::uint16_t, 29> length_base{
        3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    constexpr std::array<std::uint8_t, 29> length_extra{
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    constexpr std::array<std::uint16_t, 30> distance_base{
        1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
        33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    for (;;) {
        auto symbol = literals.read(bits);
        if (symbol < 256) {
            if (out.size() == size)
                return false;
            out.push_back(static_cast<std::uint8_t>(symbol));
            continue;
        }
        if (symbol == 256)
            return true;
        symbol -= 257;
        if (symbol >= length_base.size())
            return false;
        const std::size_t length =
            length_base[symbol] + bits.take(length_extra[symbol]);
        const auto code = distances.read(bits);
        if (code >= distance_base.size())
            return false;
        const std::size_t distance =
            distance_base[code] + bits.take(code < 4 ? 0 : code / 2 - 1);
        if (bits.failed || distance > out.size() || length > size - out.size())
            return false;
        for (std::size_t i = 0; i < length; ++i)
            out.push_back(out[out.size() - distance]);
    }
}
} // namespace

std::span<const PatchFile> patch_files() { return files; }

bool inflate_update(std::span<const std::uint8_t> packed, std::size_t size,
                    std::vector<std::uint8_t>& out) {
    out.clear();
    out.reserve(size);
    Bits bits{packed};
    for (bool last = false; !last;) {
        last = bits.take(1) != 0;
        const auto type = bits.take(2);
        if (bits.failed || type == 3)
            return false;
        if (type == 0) {
            // To the next byte, then the length alone.
            bits.hold = bits.have = 0;
            const std::size_t length = bits.take(16);
            if (bits.failed || length > size - out.size() ||
                length > packed.size() - bits.at)
                return false;
            const auto block = packed.subspan(bits.at, length);
            out.insert(out.end(), block.begin(), block.end());
            bits.at += length;
            continue;
        }
        Huffman literals, distances;
        if (!(type == 1 ? fixed_tables(literals, distances)
                        : dynamic_tables(bits, literals, distances)) ||
            !compressed(bits, literals, distances, size, out))
            return false;
    }
    return out.size() == size;
}

bool UpdatePatch::open(const std::filesystem::path& file) {
    bytes_.clear();
    std::error_code error;
    if (!is_plain_file(file) ||
        std::filesystem::file_size(file, error) != update_size || error)
        return false;
    std::vector<std::uint8_t> read(update_size);
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(read.data()),
                     static_cast<std::streamsize>(read.size())) ||
        to_hex(sha256_of(std::span<const std::uint8_t>(read))) != update_sha256)
        return false;
    bytes_ = std::move(read);
    return true;
}

bool UpdatePatch::holds(std::string_view path) { return find(path) != nullptr; }

bool UpdatePatch::unpack(std::string_view path, std::size_t size,
                         std::vector<std::uint8_t>& out) const {
    const auto* file = find(path);
    return file && ready() &&
           inflate_update(std::span<const std::uint8_t>(bytes_).subspan(
                              file->offset, file->packed),
                          size, out);
}
} // namespace tdur::launcher::disc
