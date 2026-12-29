#include "tdur/mod/perf_panel_core.hpp"

#include "perf_panel_paint.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <functional>

namespace tdur::mod::perf_panel {

void FrameWindow::add(std::uint32_t interval_us) noexcept {
    if (count_ == capacity) {
        total_us_ -= ring_[next_];
        --count_;
    }
    ring_[next_] = interval_us;
    next_ = (next_ + 1) % capacity;
    ++count_;
    total_us_ += interval_us;
    while (count_ > 1 && total_us_ > span_us) {
        total_us_ -= ring_[(next_ + capacity - count_) % capacity];
        --count_;
    }
}

void FrameWindow::clear() noexcept {
    next_ = count_ = 0;
    total_us_ = 0;
}

std::size_t FrameWindow::last(std::span<std::uint32_t> out) const noexcept {
    const auto number = std::min(out.size(), count_);
    for (std::size_t i = 0; i < number; ++i)
        out[i] = ring_[(next_ + capacity - number + i) % capacity];
    return number;
}

FrameFigures figures(const FrameWindow& window,
                     std::vector<std::uint32_t>& scratch) {
    FrameFigures result;
    scratch.resize(window.size());
    if (window.last(scratch) == 0)
        return result;
    std::uint64_t recent = 0;
    std::size_t number = 0;
    for (auto at = scratch.rbegin(); at != scratch.rend(); ++at) {
        recent += *at;
        ++number;
        if (recent >= 1'000'000)
            break;
    }
    if (recent == 0)
        return result;
    result.frame_ms =
        static_cast<double>(recent) / 1000.0 / static_cast<double>(number);
    result.fps = 1000.0 / result.frame_ms;
    std::ranges::sort(scratch, std::greater{});
    const auto slow = [&](std::size_t divisor) {
        const auto part = std::max<std::size_t>(1, scratch.size() / divisor);
        double sum = 0;
        for (std::size_t i = 0; i < part; ++i)
            sum += scratch[i];
        return sum > 0 ? 1e6 * static_cast<double>(part) / sum : 0.0;
    };
    result.low_1 = slow(100);
    result.low_01 = slow(1000);
    result.longest_ms = scratch.front() / 1000.0;
    result.valid = true;
    return result;
}

double working_share(double busy, std::uint64_t cycles,
                     std::uint64_t waited) noexcept {
    if (cycles > 0 && waited > 0)
        busy *= 1 - static_cast<double>(std::min(waited, cycles)) /
                        static_cast<double>(cycles);
    return std::clamp(busy, 0.0, 1.0);
}

Limit limit_of(const FrameFigures& frames, const Machine& machine) noexcept {
    if (!frames.valid)
        return Limit::unknown;
    // Past its budget, the picture moves to the memory of the computer.
    if (machine.vram_gb && machine.vram_budget_gb &&
        *machine.vram_budget_gb > 0 &&
        *machine.vram_gb > *machine.vram_budget_gb)
        return Limit::vram;
    // Then the cap: a thread that waits for its turn may look busy.
    if (machine.cap_fps && *machine.cap_fps > 0 &&
        frames.fps >= 0.97 * *machine.cap_fps)
        return Limit::cap;
    if (machine.gpu && *machine.gpu >= 0.90)
        return Limit::gpu;
    if (machine.cpu && *machine.cpu >= 0.90)
        return Limit::cpu;
    if (machine.busiest_thread && *machine.busiest_thread >= 0.85)
        return Limit::thread;
    if (!machine.gpu || !machine.cpu || !machine.busiest_thread)
        return Limit::unknown;
    return Limit::wait;
}

void Verdict::add(Limit limit) noexcept {
    same_ = limit == last_ ? same_ + 1 : 1;
    last_ = limit;
    if (same_ >= 3 || shown_ == Limit::unknown)
        shown_ = limit;
    ++seconds_[static_cast<std::size_t>(limit)];
    ++total_;
}

double Verdict::share(Limit limit) const noexcept {
    return total_ ? static_cast<double>(
                        seconds_[static_cast<std::size_t>(limit)]) /
                        total_
                  : 0.0;
}

std::uint64_t picture_bytes(std::uint32_t format, std::uint32_t width,
                            std::uint32_t height, std::uint32_t depth,
                            std::uint32_t levels,
                            std::uint32_t samples) noexcept {
    const auto code = [](char a, char b, char c, char d) {
        return static_cast<std::uint32_t>(a) |
               static_cast<std::uint32_t>(b) << 8 |
               static_cast<std::uint32_t>(c) << 16 |
               static_cast<std::uint32_t>(d) << 24;
    };
    std::uint64_t block = 0, pixel = 0; // bytes per 4 x 4 block, per pixel
    if (format == code('D', 'X', 'T', '1') ||
        format == code('A', 'T', 'I', '1'))
        block = 8;
    else if (format == code('D', 'X', 'T', '2') ||
             format == code('D', 'X', 'T', '3') ||
             format == code('D', 'X', 'T', '4') ||
             format == code('D', 'X', 'T', '5') ||
             format == code('A', 'T', 'I', '2'))
        block = 16;
    else if (format == code('I', 'N', 'T', 'Z') ||
             format == code('D', 'F', '2', '4') ||
             format == code('R', 'A', 'W', 'Z'))
        pixel = 4;
    else if (format == code('D', 'F', '1', '6'))
        pixel = 2;
    else
        switch (format) {
        case 28: // A8
        case 50: // L8
            pixel = 1;
            break;
        case 23:  // R5G6B5
        case 24:  // X1R5G5B5
        case 25:  // A1R5G5B5
        case 26:  // A4R4G4B4
        case 51:  // A8L8
        case 60:  // V8U8
        case 70:  // D16_LOCKABLE
        case 73:  // D15S1
        case 80:  // D16
        case 81:  // L16
        case 111: // R16F
            pixel = 2;
            break;
        case 21:  // A8R8G8B8
        case 22:  // X8R8G8B8
        case 31:  // A2B10G10R10
        case 32:  // A8B8G8R8
        case 33:  // X8B8G8R8
        case 34:  // G16R16
        case 35:  // A2R10G10B10
        case 63:  // Q8W8V8U8
        case 71:  // D32
        case 75:  // D24S8
        case 77:  // D24X8
        case 79:  // D24X4S4
        case 82:  // D32F_LOCKABLE
        case 83:  // D24FS8
        case 112: // G16R16F
        case 114: // R32F
            pixel = 4;
            break;
        case 36:  // A16B16G16R16
        case 113: // A16B16G16R16F
        case 115: // G32R32F
            pixel = 8;
            break;
        case 116: // A32B32G32R32F
            pixel = 16;
            break;
        default:
            return 0;
        }
    std::uint64_t total = 0;
    depth = std::max(depth, 1u);
    for (std::uint32_t level = 0; width && height; ++level) {
        total += (block ? static_cast<std::uint64_t>((width + 3) / 4) *
                              ((height + 3) / 4) * block
                        : static_cast<std::uint64_t>(width) * height * pixel) *
                 depth;
        if ((levels && level + 1 >= levels) ||
            (width == 1 && height == 1 && depth == 1))
            break;
        width = std::max(width / 2, 1u);
        height = std::max(height / 2, 1u);
        depth = std::max(depth / 2, 1u);
    }
    return total * std::max(samples, 1u);
}

int Font::width(std::u32string_view text) const noexcept {
    int total = 0;
    for (const auto letter : text)
        if (const auto found = glyphs.find(letter); found != glyphs.end())
            total += found->second.advance;
    return total;
}

FaceSize face_size(Face face) noexcept {
    switch (face) {
    case Face::figure:
        return {50, 700};
    case Face::title:
        return {14, 700};
    case Face::value:
        return {14, 600};
    case Face::label:
        return {13, 400};
    default:
        return {11, 400};
    }
}

View next_view(View view) noexcept {
    return view == View::hidden   ? View::simple
           : view == View::simple ? View::full
                                  : View::hidden;
}

View drawn_view(View chosen, std::string_view place) noexcept {
    return chosen == View::full && place.contains(" world=0") ? View::simple
                                                              : chosen;
}

double panel_scale(std::uint32_t lines) noexcept {
    return std::clamp(std::floor(lines / 720.0 * 4) / 4, 0.5, 4.0);
}

Place panel_place(int width) noexcept {
    return {static_cast<int>(width * 0.08), static_cast<int>(width * 0.05)};
}

Size panel_size(View view, double scale) noexcept {
    const int width = view == View::full ? 330 : 290;
    const int height = view == View::full ? 418 : 148;
    return {static_cast<int>(std::lround(width * scale)),
            static_cast<int>(std::lround(height * scale))};
}

namespace {

std::u32string wide(const char* format, double value) {
    std::array<char, 48> text{};
    const int length = std::snprintf(text.data(), text.size(), format, value);
    return length > 0 && static_cast<std::size_t>(length) < text.size()
               ? std::u32string(text.data(), text.data() + length)
               : std::u32string();
}
std::u32string number(const char* format, double value, bool french) {
    auto text = wide(format, value);
    if (french)
        std::ranges::replace(text, U'.', U',');
    return text;
}

std::u32string_view limit_text(Limit limit, bool french) {
    switch (limit) {
    case Limit::vram:
        return french ? U"Mémoire vidéo dépassée" : U"Video memory exceeded";
    case Limit::cap:
        return french ? U"Limité par le plafond" : U"Limited by the frame cap";
    case Limit::gpu:
        return french ? U"Limité par la carte graphique"
                      : U"Limited by the GPU";
    case Limit::cpu:
        return french ? U"Limité par le processeur" : U"Limited by the CPU";
    case Limit::thread:
        return french ? U"Limité par le jeu : un seul cœur"
                      : U"Limited by the game: one core";
    case Limit::wait:
        return french ? U"Limité par le jeu : il attend"
                      : U"Limited by the game: it waits";
    default:
        return french ? U"Limite non mesurée" : U"Limit not measured";
    }
}

// What to do about it, or what it means.
std::u32string advice(Limit limit, const Machine& m, bool french) {
    switch (limit) {
    case Limit::vram:
    case Limit::gpu:
        return french ? U"Baisser l'anticrénelage ou la définition"
                      : U"Lower the antialiasing or the resolution";
    case Limit::cap:
        return (french ? U"Réglable dans le lanceur : "
                       : U"Set in the launcher: ") +
               wide("%.0f", m.cap_fps.value_or(0)) +
               (french ? U" images/s" : U" fps");
    case Limit::cpu:
        return french ? U"Tous ses cœurs sont occupés"
                      : U"All of its cores are busy";
    case Limit::thread:
        return (french ? U"Un fil à " : U"One thread at ") +
               wide(french ? "%.0f %%" : "%.0f%%",
                    100 * m.busiest_thread.value_or(0)) +
               (french ? U", le reste du processeur est libre"
                       : U", the rest of the CPU is free");
    case Limit::wait:
        return french ? U"Ni la carte ni le processeur ne sont pleins"
                      : U"Neither the GPU nor the CPU is full";
    default:
        return {};
    }
}

struct UseStyle {
    std::u32string_view french, english;
    Colour colour;
};
constexpr std::array<UseStyle, use_count> use_styles{
    {{U"Textures", U"Textures", {56, 189, 248}},
     {U"Images de rendu", U"Render targets", {129, 140, 248}},
     {U"Géométrie", U"Geometry", {45, 212, 191}},
     {U"Affichage du mod", U"Mod overlay", {186, 230, 253}}}};
constexpr Colour other_use{84, 118, 152};

} // namespace

void draw(const Content& content, View view, double scale, const Fonts& fonts,
          Image& image) {
    const auto size = panel_size(view, scale);
    image.width = size.width;
    image.height = size.height;
    image.pixels.assign(static_cast<std::size_t>(size.width) *
                            static_cast<std::size_t>(size.height),
                        0);
    if (view == View::hidden)
        return;
    const bool full = view == View::full, french = content.french;
    const double width = full ? 330 : 290, height = full ? 418 : 148;
    Painter paint(image, scale, fonts);
    paint_background(paint, image);
    paint.text(14, 23, U"PROJECT O\u02BBAHU", Face::title, white);
    const auto version = content.version.empty()
                             ? content.version
                             : content.version + U" \u00B7 ";
    paint.text(width - 14, 23, version + content.renderer, Face::fine, cyan,
               Align::right);
    const auto& f = content.frames;
    const std::u32string absent = U"n/a";
    const double end = paint.text(14, 70, f.valid ? wide("%.0f", f.fps) : U"--",
                                  Face::figure, white);
    paint.text(end + 7, 81, french ? U"IPS" : U"FPS", Face::title, cyan);
    paint.text(width - 14, 61,
               f.valid ? number("%.1f ms", f.frame_ms, french) : absent,
               Face::value, white, Align::right);
    const auto low = [&](double value) {
        return f.valid ? wide("%.0f", value) : absent;
    };
    paint.text(width - 14, 81,
               (french ? U"1 % bas  " : U"1% low  ") + low(f.low_1),
               Face::value, grey, Align::right);

    const double top = full ? 96 : 102, tall = full ? 62 : 46,
                 axis = full ? 34 : 0;
    constexpr double highest = 36;
    paint.box(0, top, width, tall, {4, 13, 26, 190});
    for (const double ms : {1000.0 / 60.0, 1000.0 / 30.0}) {
        const double y = top + tall - 3 - (tall - 8) * ms / highest;
        paint.box(axis, y, width - axis, 1, rule);
        if (full)
            paint.text(axis - 5, y, wide("%.0f", ms), Face::fine, grey,
                       Align::right);
    }
    paint.curve(content.graph, axis, top, width - axis, tall, highest);

    if (full) {
        const auto cell = [&](double x, std::u32string_view name,
                              const std::u32string& value) {
            paint.text(x, 172, name, Face::fine, grey);
            paint.text(x, 188, value, Face::value, white);
        };
        cell(14, french ? U"1 % bas" : U"1% low", low(f.low_1));
        cell(100, french ? U"0,1 % bas" : U"0.1% low", low(f.low_01));
        cell(194, french ? U"Pire, derni\u00E8re min" : U"Longest, last min",
             f.valid ? number("%.1f ms", f.longest_ms, french) : absent);
        const auto& m = content.machine;
        const auto limit = content.verdict.shown();
        // Amber: what the hardware is not to blame for.
        const auto tint = limit == Limit::thread || limit == Limit::wait ||
                                  limit == Limit::vram
                              ? amber
                          : limit == Limit::unknown ? grey
                                                    : cyan;
        paint.box(0, 200, width, 42, {16, 44, 72, 235});
        paint.box(0, 200, 4, 42, tint);
        paint.text(14, 213, limit_text(limit, french), Face::title, tint);
        paint.text(14, 230, advice(limit, m, french), Face::fine, grey);
        const auto percent = [&](const std::optional<double>& value) {
            return value ? wide(french ? "%.0f %%" : "%.0f%%",
                                100 * std::clamp(*value, 0.0, 1.0))
                         : absent;
        };
        const auto gauge = [&](double y, std::u32string_view name,
                               const std::u32string& value,
                               std::optional<double> part) {
            paint.text(14, y, name, Face::label, grey);
            constexpr double x = 92;
            const double length = width - 92 - 104;
            paint.box(x, y - 3, length, 6, rule, 3);
            if (part)
                paint.box(x, y - 3,
                          std::max(6.0, length * std::clamp(*part, 0.0, 1.0)),
                          6, *part >= 0.9 ? amber : cyan, 3);
            paint.text(width - 14, y, value, Face::value, white, Align::right);
        };
        const auto memory = [&](double y, std::u32string_view name,
                                const std::optional<double>& used,
                                const std::optional<double>& whole) {
            const bool known = used && whole && *whole > 0;
            gauge(y, name,
                  known ? number("%.1f", *used, french) + U" / " +
                              wide("%.0f", *whole) + (french ? U" Go" : U" GB")
                        : absent,
                  known ? std::optional(*used / *whole) : std::nullopt);
        };
        gauge(257, U"GPU", percent(m.gpu), m.gpu);
        gauge(275, U"CPU", percent(m.cpu), m.cpu);
        memory(293, U"RAM", m.ram_gb, m.ram_limit_gb);

        // One bar for the whole budget, cut by what takes it.
        const bool known =
            m.vram_gb && m.vram_budget_gb && *m.vram_budget_gb > 0;
        const bool over = known && *m.vram_gb > *m.vram_budget_gb;
        const std::u32string unit = french ? U" Go" : U" GB";
        paint.text(14, 312, U"VRAM", Face::label, grey);
        paint.text(width - 14, 312,
                   known ? number("%.1f", *m.vram_gb, french) + U" / " +
                               number("%.1f", *m.vram_budget_gb, french) + unit
                         : absent,
                   Face::value, over ? amber : white, Align::right);
        const double length = width - 28;
        paint.box(14, 322, length, 8, rule, 3);
        const VideoUses uses = m.uses.value_or(VideoUses{});
        double followed = 0;
        for (const double use : uses)
            followed += use;
        const double other = known ? std::max(0.0, *m.vram_gb - followed) : 0.0;
        if (known) {
            // Over the budget the bar is the use, its mark is the budget.
            const double whole =
                std::max({*m.vram_budget_gb, *m.vram_gb, followed});
            double at = 14;
            const auto segment = [&](double gb, Colour colour) {
                const double wide_part = length * gb / whole;
                if (wide_part > 0)
                    paint.box(at, 322, wide_part, 8, colour);
                at += wide_part;
            };
            for (std::size_t i = 0; i < use_count; ++i)
                segment(uses[i], use_styles[i].colour);
            segment(other, other_use);
            if (over)
                paint.box(14 + length * *m.vram_budget_gb / whole - 1, 319, 2,
                          14, amber);
        }
        const auto legend = [&](std::size_t place, Colour colour,
                                std::u32string_view name,
                                std::optional<double> gb) {
            const double x = place % 2 ? 172 : 14;
            const double y = 343 + 14 * static_cast<double>(place / 2);
            paint.box(x, y - 4, 8, 8, colour, 2);
            paint.text(x + 13, y, name, Face::fine, grey);
            paint.text(place % 2 ? width - 14 : 158, y,
                       !gb         ? absent
                       : *gb < 0.1 ? wide("%.0f", *gb * 1024) +
                                         (french ? U" Mo" : U" MB")
                                   : number("%.1f", *gb, french) + unit,
                       Face::fine, white, Align::right);
        };
        for (std::size_t i = 0; i < use_count; ++i)
            legend(i, use_styles[i].colour,
                   french ? use_styles[i].french : use_styles[i].english,
                   m.uses ? std::optional(uses[i]) : std::nullopt);
        legend(4, other_use, french ? U"Pilote et autres" : U"Driver, other",
               known && m.uses ? std::optional(other) : std::nullopt);
        legend(5, rule, french ? U"Prise sur la RAM" : U"Taken from RAM",
               m.shared_gb);

        // The screen, and where its variable rate stops.
        if (m.screen_hz) {
            const bool past = f.valid && f.fps > 1.01 * *m.screen_hz;
            paint.text(14, 389,
                       (french ? U"Écran " : U"Screen ") +
                           wide("%.0f Hz", *m.screen_hz) +
                           (!m.vrr_possible ? U""
                            : past          ? (french ? U" · au-delà du VRR"
                                                      : U" · past the VRR range")
                                            : (french ? U" · VRR possible"
                                                      : U" · VRR possible")),
                       Face::fine, m.vrr_possible && past ? amber : grey);
        }
        paint.text(14, 405,
                   content.notice.empty() ? content.picture : content.notice,
                   Face::fine, content.notice.empty() ? grey : cyan);
        paint.text(width - 14, 405,
                   french ? U"Maj+F9  enregistrer" : U"Shift+F9  save a report",
                   Face::fine, cyan, Align::right);
    }
    paint.clip(10);
    paint.box(0, 0, width, height, border, 10, 1);
}

std::string report(const Content& content) {
    const auto narrow = [](const std::u32string& text) {
        std::string out;
        for (const auto letter : text)
            out += letter < 128 ? static_cast<char>(letter)
                                : (letter == U'\u00D7' ? 'x' : '-');
        return out;
    };
    std::string out = "Project O'ahu performance report\r\n";
    const auto line = [&](std::string_view name, const std::string& value) {
        out += std::string(name) + ": " + value + "\r\n";
    };
    const auto figure = [](bool known, const char* format, double value) {
        std::array<char, 48> text{};
        if (!known ||
            std::snprintf(text.data(), text.size(), format, value) <= 0)
            return std::string("not measured");
        return std::string(text.data());
    };
    const auto optional = [&](const char* format,
                              const std::optional<double>& value,
                              double factor = 1) {
        return figure(value.has_value(), format, value.value_or(0) * factor);
    };
    const auto& f = content.frames;
    const auto& m = content.machine;
    line("Version", narrow(content.version));
    line("Renderer", narrow(content.renderer));
    line("Picture", narrow(content.picture));
    line("Frames per second", figure(f.valid, "%.1f", f.fps));
    line("Frame time", figure(f.valid, "%.2f ms", f.frame_ms));
    line("1% low", figure(f.valid, "%.1f", f.low_1));
    line("0.1% low", figure(f.valid, "%.1f", f.low_01));
    line("Longest frame, last minute",
         figure(f.valid, "%.1f ms", f.longest_ms));
    const auto& verdict = content.verdict;
    line("Verdict", narrow(std::u32string(limit_text(verdict.shown(), false))));
    for (std::size_t i = 0; i < static_cast<std::size_t>(Limit::count); ++i)
        if (const auto limit = static_cast<Limit>(i); verdict.share(limit) > 0)
            line(
                "  " + narrow(std::u32string(limit_text(limit, false))),
                figure(true, "%.0f%% of the time", 100 * verdict.share(limit)));
    line("Measured for", std::to_string(verdict.seconds()) + " s");
    line("Frame cap", optional("%.0f", m.cap_fps));
    line("Screen", optional("%.0f Hz", m.screen_hz));
    line("Variable refresh rate",
         m.vrr_possible ? "allowed by the game" : "not allowed");
    line("Busiest game thread", optional("%.0f%%", m.busiest_thread, 100));
    line("CPU", optional("%.0f%%", m.cpu, 100));
    line("GPU", optional("%.0f%%", m.gpu, 100));
    line("Game memory", optional("%.2f GB", m.ram_gb));
    line("Video memory", optional("%.2f GB", m.vram_gb));
    line("Video memory budget", optional("%.2f GB", m.vram_budget_gb));
    line("Graphics memory in RAM", optional("%.2f GB", m.shared_gb));
    if (m.uses)
        for (std::size_t i = 0; i < use_count; ++i)
            line("  " + narrow(std::u32string(use_styles[i].english)) +
                     " (estimated)",
                 figure(true, "%.0f MB", (*m.uses)[i] * 1024));
    return out;
}

std::string minute_line(const FrameFigures& frames, const Machine& machine,
                        const Verdict& verdict, std::string_view place) {
    std::string out;
    // Machine-readable values keep a dot even if the host changed LC_NUMERIC.
    const auto add = [&out](const char* name, int precision, double value) {
        std::array<char, 48> text{};
        const auto result =
            std::to_chars(text.data(), text.data() + text.size(), value,
                          std::chars_format::fixed, precision);
        if (result.ec != std::errc{})
            return;
        if (!out.empty())
            out += ' ';
        out += name;
        out += '=';
        out.append(text.data(), result.ptr);
    };
    if (frames.valid) {
        add("fps", 1, frames.fps);
        add("low1", 1, frames.low_1);
        add("low01", 1, frames.low_01);
        add("longest_ms", 1, frames.longest_ms);
    }
    const auto maybe = [&](const char* name, int precision,
                           const std::optional<double>& value,
                           double factor = 1) {
        if (value)
            add(name, precision, *value * factor);
    };
    maybe("thread_pct", 0, machine.busiest_thread, 100);
    maybe("cpu_pct", 0, machine.cpu, 100);
    maybe("gpu_pct", 0, machine.gpu, 100);
    maybe("vram_mb", 0, machine.vram_gb, 1024);
    maybe("budget_mb", 0, machine.vram_budget_gb, 1024);
    maybe("ram_mb", 0, machine.ram_gb, 1024);
    maybe("cap", 0, machine.cap_fps);
    // What held the frames back most of this minute.
    static constexpr std::array<const char*,
                                static_cast<std::size_t>(Limit::count)>
        names{"unknown", "vram", "cap", "gpu", "cpu", "thread", "wait"};
    std::size_t most = 0;
    for (std::size_t i = 1; i < names.size(); ++i)
        if (verdict.share(static_cast<Limit>(i)) >
            verdict.share(static_cast<Limit>(most)))
            most = i;
    if (verdict.seconds() > 0) {
        out += std::string(out.empty() ? "" : " ") + "limit=" + names[most];
        add("limit_pct", 0, 100 * verdict.share(static_cast<Limit>(most)));
    }
    if (!place.empty())
        out += (out.empty() ? "" : " ") + std::string(place);
    return out;
}

} // namespace tdur::mod::perf_panel
