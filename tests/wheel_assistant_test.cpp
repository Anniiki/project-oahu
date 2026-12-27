#include "tdur/input/wheel_assistant.hpp"

#include <cstdio>

using namespace tdur::input::wheel;

namespace {

int checks = 0;
int failures = 0;
void expect(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL %s\n", what);
    }
}

// An unused device, a base (X, 20 buttons, a hat), pedals (X, Y, Z reversed)
// and a shifter (buttons).
struct Rig {
    std::vector<std::optional<DeviceState>> states;
    std::uint64_t now = 1000;
    Assistant assistant{{{9, 9, 0}, {1, 1, 0}, {2, 2, 0}, {3, 3, 0}}, 40};

    Rig() : states(4) {
        for (auto& state : states)
            state.emplace();
        states[0]->has_axis.set(0);
        states[0]->axes[0] = 30000;
        states[1]->has_axis.set(0);
        states[1]->axes[0] = kAxisCentre;
        for (std::size_t a = 0; a < 3; ++a) {
            states[2]->has_axis.set(a);
            states[2]->axes[a] = kAxisMax;
        }
        step();
    }
    void step(std::uint64_t ms = 10) {
        now += ms;
        assistant.observe(states, now);
    }
    void axis(std::size_t device, std::size_t index, std::int32_t end) {
        auto& value = states[device]->axes[index];
        const auto rest = value;
        for (int i = 1; i <= 20; ++i) {
            value = rest + (end - rest) * i / 20;
            step();
        }
        for (int i = 19; i >= 0; --i) {
            value = rest + (end - rest) * i / 20;
            step();
        }
        for (int i = 0; i < 40; ++i)
            step();
    }
    void button(std::size_t device, std::size_t index) {
        step(); // nobody presses at the very instant of the question
        states[device]->buttons.set(index);
        step();
        states[device]->buttons.reset(index);
        step();
    }
    void hat(std::uint32_t way) {
        step(); // nobody presses at the very instant of the question
        states[1]->hats[0] = way;
        step();
        states[1]->hats[0] = kHatCentred;
        step();
    }
    void drive() {
        axis(1, 0, 0);
        axis(1, 0, kAxisMax);
        axis(2, 1, 0);
        axis(2, 0, 0);
    }
    const Source* source(Control control) {
        kept = assistant.setup();
        const auto& found = kept.sources[static_cast<std::size_t>(control)];
        return found ? &*found : nullptr;
    }
    WheelSetup kept;
};

void test_whole() {
    Rig rig;
    expect(rig.assistant.control() == Control::steer_left &&
               !rig.assistant.can_skip() && !rig.assistant.skip() &&
               !rig.assistant.back(),
           "whole: steering first, never skipped");
    rig.drive();
    expect(rig.assistant.control() == Control::shift_up &&
               can_drive(rig.assistant.setup()),
           "whole: four moves are enough to drive");
    rig.button(1, 4);
    rig.button(1, 5);
    rig.button(1, 0);
    // The button of another command: said, and asked again.
    rig.button(1, 0);
    expect(rig.assistant.control() == Control::cancel &&
               rig.assistant.note() == Note::already_used &&
               rig.assistant.used_by() == Control::confirm,
           "whole: a button serves once");
    rig.button(1, 1);
    expect(rig.assistant.note() == Note::none, "whole: note gone");
    rig.hat(0);
    expect(rig.assistant.control() == Control::pause,
           "whole: the hat gives the four directions");
    const auto* left = rig.source(Control::left);
    expect(left != nullptr && left->kind == SourceKind::hat &&
               left->way == HatWay::left,
           "whole: left on the hat");
    for (std::size_t i = 6; i < 11; ++i)
        rig.button(1, i); // pause to lights
    expect(rig.assistant.control() == Control::handbrake &&
               rig.assistant.skip(),
           "whole: no handbrake");
    rig.axis(2, 2, 0);
    for (std::size_t i = 0; i < 8; ++i)
        rig.button(3, i);
    expect(rig.assistant.finished() && !rig.assistant.skip(),
           "whole: finished");
    const auto setup = rig.assistant.setup();
    expect(setup.devices.size() == 3 && setup.devices[0].vendor == 1 &&
               setup.force_percent == 40,
           "whole: the unused device is left out");
    expect(has_gate(setup) && rig.source(Control::gear_1)->device == 2 &&
               rig.source(Control::clutch)->device == 1 &&
               rig.source(Control::clutch)->index == 2,
           "whole: sources follow their devices");
    const auto text = write_setup(setup);
    const auto read = read_setup(text);
    expect(read && *read == setup, "whole: written and read back");
    expect(rig.assistant.back() &&
               rig.assistant.control() == Control::gear_reverse,
           "whole: back from the end");
}

void test_skip_and_back() {
    Rig rig;
    rig.drive();
    while (rig.assistant.control() != Control::up)
        rig.assistant.skip();
    rig.hat(0);
    expect(rig.assistant.back() && rig.assistant.control() == Control::up &&
               rig.source(Control::left) == nullptr,
           "back: the hat's directions are forgotten together");
    rig.button(1, 12); // directions on buttons
    expect(rig.assistant.control() == Control::down,
           "back: the others are asked again");
    while (rig.assistant.control() != Control::gear_1)
        rig.assistant.skip();
    rig.assistant.skip();
    expect(rig.assistant.finished(), "skip: no first gear, no gears");
    expect(rig.assistant.back() && rig.assistant.control() == Control::gear_1,
           "back: to the first gear");
    rig.button(3, 0);
    expect(rig.assistant.control() == Control::gear_2,
           "back: the gears are asked again");
}

void test_unplugged() {
    Rig rig;
    const auto pedals = rig.states[2];
    rig.states[2].reset();
    rig.step();
    expect(rig.assistant.note() == Note::unplugged, "unplugged: said");
    rig.states[2] = pedals;
    rig.step();
    expect(rig.assistant.note() == Note::none &&
               rig.assistant.control() == Control::steer_left,
           "unplugged: goes on once back");
    rig.drive();
    expect(can_drive(rig.assistant.setup()), "unplugged: then learns");
    // Both pedals on one axis, one each way.
    Rig shared;
    shared.states[2]->axes[0] = kAxisCentre;
    shared.step();
    shared.axis(1, 0, 0);
    shared.axis(1, 0, kAxisMax);
    shared.axis(2, 0, 0);
    shared.axis(2, 0, 0);
    expect(shared.assistant.note() == Note::already_used &&
               shared.assistant.control() == Control::brake,
           "shared: the same way twice is refused");
    shared.axis(2, 0, kAxisMax);
    expect(shared.assistant.control() == Control::shift_up,
           "shared: the other way is taken");
}

} // namespace

void test_presets() {
    DeviceState rest;
    rest.has_axis.set(0);
    rest.axes[0] = kAxisCentre;
    for (const DeviceKey key :
         {DeviceKey{0x046D, 0xC24F, 0}, DeviceKey{0x346E, 2, 0},
          DeviceKey{0x0EB7, 0x20, 0},
          DeviceKey{0, 0, 1, DeviceKey::Bus::xbox_wheel}}) {
        Assistant assistant({{0x0EB7, 0x183B, 0}, key}, 30);
        expect(assistant.step() == 0 && assistant.suggest(1, rest) &&
                   assistant.control() == Control::throttle,
               "base: pedals learnt separately");
        const auto setup = assistant.setup();
        expect(setup.devices.size() == 1 && setup.devices[0] == key &&
                   setup.force_percent == 0 && !can_drive(setup) &&
                   setup.sources[0] && setup.sources[0]->full == 0 &&
                   setup.sources[1] && setup.sources[1]->full == kAxisMax,
               "base: only centred steering, no force");
        expect(assistant.back() && assistant.back() && assistant.step() == 0,
               "base: return to manual learning");
    }
    Assistant pad({{0, 0, 0, DeviceKey::Bus::xbox_manual}}, 0);
    expect(!pad.suggest(0, rest), "base: no preset on ambiguous Xbox slot");
    Assistant pedals({{0x0EB7, 0x183B, 0}}, 0);
    expect(!pedals.suggest(0, rest), "base: never infer from vendor");
    rest.axes[0] = 0;
    Assistant turned({{0x046D, 0xC24F, 0}}, 0);
    expect(!turned.suggest(0, rest), "base: not centred");
    const auto setup = read_setup(
        "tdur-wheel 1\nxinput 2 manual\ndevice 346e 0000 0\nforce 0\n");
    expect(setup && read_setup(write_setup(*setup)) == setup &&
               setup->devices[0].bus == DeviceKey::Bus::xbox_manual,
           "Xbox: distinct slot");
    expect(!read_setup("tdur-wheel 1\nxinput 4 wheel\n") &&
               !read_setup("tdur-wheel 1\nxinput 0 manual\nxinput 0 wheel\n"),
           "Xbox: no bad or duplicate slot");
}

int main() {
    test_presets();
    test_whole();
    test_skip_and_back();
    test_unplugged();
    std::printf("wheel assistant: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
