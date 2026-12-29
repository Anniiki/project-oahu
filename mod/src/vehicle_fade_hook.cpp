// Runtime of the appearance of a vehicle marked for removal (new
// policy). See vehicle_fade.hpp.
//
// One Detours detour of 0x00926560 (stdcall, three arguments), attached at
// the process attach. Before the game's own update, on its thread, the state
// of the vehicle is read and, when it is stuck transparent, its opacity (and
// the byte that ends the appearance) is written. ASCII only.
#include "tdur/mod/vehicle_fade.hpp"

#include "tdur/mod/observation_hooks.hpp"

#include <windows.h>

#include <detours.h>

#include <array>
#include <bit>
#include <cstdio>
#include <cstring>

namespace {
using namespace tdur::mod::vehicle_fade;

using Update = void(__stdcall*)(std::uint8_t*, float, float);
Update real_update = nullptr;

constexpr unsigned LineQuota = 64;
// Game's thread only.
unsigned lines = 0;

template <class T>
T Get(const std::uint8_t* base, std::uint32_t offset) noexcept {
    T value{};
    std::memcpy(&value, base + offset, sizeof(value));
    return value;
}

void Report(const std::uint8_t* vehicle, float before, float now) noexcept {
    if (lines >= LineQuota)
        return;
    ++lines;
    char text[160]{};
    std::snprintf(text, sizeof(text),
                  "vehicle-fade-finished kind=%lu from=%.3f time=%.2f "
                  "opaque_at=%.2f line=%u",
                  static_cast<unsigned long>(Get<std::uint32_t>(vehicle, Kind)),
                  static_cast<double>(before), static_cast<double>(now),
                  static_cast<double>(Get<float>(vehicle, OpaqueAt)), lines);
    TdurObservationRecord(text, ERROR_SUCCESS);
}

void Finish(std::uint8_t* vehicle, float now) noexcept {
    // The common case, decided on one byte: not marked.
    if (vehicle == nullptr || vehicle[Marked] == 0 || vehicle[Fading] == 0)
        return;
    const auto* car = Get<const std::uint8_t*>(vehicle, Car);
    const auto* limits =
        Get<const std::uint8_t*>(reinterpret_cast<const std::uint8_t*>(
                                     static_cast<std::uintptr_t>(LimitsCell)),
                                 0);
    if (car == nullptr || limits == nullptr)
        return;
    auto* slot = Get<std::uint8_t*>(car, DisplaySlot);
    if (slot == nullptr)
        return;
    const State state{true,
                      true,
                      Get<float>(vehicle, RemoveAt),
                      Get<float>(vehicle, OpaqueAt),
                      Get<float>(limits, Duration),
                      Get<float>(slot, Opacity)};
    const Step step = Advance(state, now);
    if (!step.write)
        return;
    std::memcpy(slot + Opacity, &step.opacity, sizeof(step.opacity));
    if (step.finished) {
        vehicle[Fading] = 0;
        const DWORD saved = GetLastError();
        Report(vehicle, state.opacity, now);
        SetLastError(saved);
    }
}

void __stdcall OnUpdate(std::uint8_t* vehicle, float elapsed,
                        float now) noexcept {
    Finish(vehicle, now);
    real_update(vehicle, elapsed, now);
}

bool Refuse(const char* cause, const char* got = "none") noexcept {
    char text[128]{};
    std::snprintf(text, sizeof(text), "vehicle-fade-refused cause=%s got=%s",
                  cause, got);
    TdurObservationRecord(text, ERROR_INVALID_DATA);
    return false;
}

bool SameBytes(const Guard& guard) noexcept {
    const auto* address = reinterpret_cast<const std::uint8_t*>(
        static_cast<std::uintptr_t>(guard.address));
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info) ||
        info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD) != 0 ||
        (info.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY)) == 0 ||
        address + guard.bytes.size() >
            static_cast<const std::uint8_t*>(info.BaseAddress) +
                info.RegionSize)
        return false;
    return std::memcmp(address, guard.bytes.data(), guard.bytes.size()) == 0;
}

bool Arm() noexcept {
    std::array<wchar_t, 4> verified{};
    if (GetEnvironmentVariableW(L"TDUR_RETAIL_EXECUTABLE_VERIFIED",
                                verified.data(),
                                static_cast<DWORD>(verified.size())) != 1 ||
        verified[0] != L'1')
        return Refuse("identity");
    if (GetModuleHandleW(nullptr) != reinterpret_cast<HMODULE>(0x00400000))
        return Refuse("image-base");
    for (const auto& guard : Guards)
        if (!SameBytes(guard))
            return Refuse("bytes", guard.name);
    real_update =
        std::bit_cast<Update>(static_cast<std::uintptr_t>(UpdateAddress));
    // Process attach: the only thread of the process runs this code.
    LONG result = DetourTransactionBegin();
    if (result == NO_ERROR)
        result = DetourUpdateThread(GetCurrentThread());
    if (result == NO_ERROR)
        result = DetourAttach(&reinterpret_cast<PVOID&>(real_update),
                              reinterpret_cast<PVOID>(OnUpdate));
    if (result == NO_ERROR)
        result = DetourTransactionCommit();
    else
        DetourTransactionAbort();
    if (result != NO_ERROR) {
        TdurObservationRecord("vehicle-fade-hook-failed",
                              static_cast<DWORD>(result));
        return false;
    }
    TdurObservationRecord("vehicle-fade-armed policy=new entry=0x00926560",
                          ERROR_SUCCESS);
    return true;
}

} // namespace

bool TdurInstallVehicleFade() noexcept {
    std::array<wchar_t, 4> value{};
    if (GetEnvironmentVariableW(L"TDUR_VEHICLE_FADE", value.data(),
                                static_cast<DWORD>(value.size())) == 1 &&
        value[0] == L'0') {
        TdurObservationRecord("vehicle-fade-off", ERROR_SUCCESS);
        return false;
    }
    return Arm();
}
