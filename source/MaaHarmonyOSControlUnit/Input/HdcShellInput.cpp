#include "HdcShellInput.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>

#include "Base/HdcOutput.h"
#include "HarmonyOSKeyMap.h"
#include "MaaUtils/Logger.h"

using namespace std::chrono_literals;

MAA_CTRL_UNIT_NS_BEGIN

namespace
{

constexpr auto kInputTimeout = 20s;

// Framework composites (Click, ClickKey) are a down, a short sleep and an up.
// Anything shorter than this is committed as a click instead of a hold.
constexpr int64_t kClickThresholdMs = 300;

// `uinput -i` and the smooth time of `-T -m` are bounded by the device.
constexpr int64_t kMinEventTimeMs = 1;
constexpr int64_t kMaxEventTimeMs = 15000;

// Fallback press duration for keys that are tapped instead of held; matches the
// sleep ControllerAgent inserts between a click key down and its up.
constexpr int64_t kTapEventTimeMs = 50;

int64_t clamp_event_time_ms(int64_t milliseconds)
{
    return std::clamp(milliseconds, kMinEventTimeMs, kMaxEventTimeMs);
}

int64_t elapsed_ms(std::chrono::steady_clock::time_point from)
{
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    return clamp_event_time_ms(elapsed);
}

} // namespace

HdcShellInput::HdcShellInput(const HdcConnection& connection, MaaHarmonyOSInputMethod input_methods)
    : connection_(connection)
    , input_methods_(input_methods)
{
}

MaaControllerFeature HdcShellInput::get_features() const
{
    // Click and ClickKey have to be composited by the framework: `uinput` can
    // only inject a whole press-hold-release, never a lone click event. Without
    // these bits MultiSwipe is rejected outright and Click degrades to an atomic
    // command that cannot carry a duration.
    return MaaControllerFeature_UseMouseDownAndUpInsteadOfClick | MaaControllerFeature_UseKeyboardDownAndUpInsteadOfClick;
}

bool HdcShellInput::check_contact(int contact) const
{
    // contact is the framework finger id, the first finger is 0. `uinput` can
    // drive several fingers only inside a single command, which the framework
    // never issues, so anything past the first finger is rejected instead of
    // being silently merged into it.
    if (contact == 0) {
        return true;
    }

    LogError << "HdcShellInput only supports a single touch contact" << VAR(contact);
    return false;
}

bool HdcShellInput::run_ui_input(const std::string& command) const
{
    if (input_methods_ != MaaHarmonyOSInputMethod_HdcShell) {
        LogError << "HdcShellInput requires exactly MaaHarmonyOSInputMethod_HdcShell" << VAR(input_methods_);
        return false;
    }

    std::string output;
    if (!connection_.run_shell(command, kInputTimeout, output)) {
        LogError << "HarmonyOS input command failed" << VAR(command);
        return false;
    }
    if (!hdc_output::input_ok(output)) {
        LogError << "HarmonyOS input command returned an error" << VAR(command) << VAR(output);
        return false;
    }
    return true;
}

bool HdcShellInput::click(int x, int y)
{
    LogInfo << VAR(x) << VAR(y);
    return run_ui_input(std::format("uitest uiInput click {} {}", x, y));
}

bool HdcShellInput::swipe(int x1, int y1, int x2, int y2, int duration)
{
    const int velocity = hdc_output::swipe_duration_to_velocity(x1, y1, x2, y2, duration);
    LogInfo << VAR(x1) << VAR(y1) << VAR(x2) << VAR(y2) << VAR(duration) << VAR(velocity);
    return run_ui_input(std::format("uitest uiInput swipe {} {} {} {} {}", x1, y1, x2, y2, velocity));
}

bool HdcShellInput::touch_down(int contact, int x, int y, int pressure)
{
    if (!check_contact(contact)) {
        return false;
    }

    // Accounting only: the device cannot hold a press across two commands, so
    // nothing is injected until touch_up commits the whole gesture.
    pending_touch_ = PendingTouch {
        .down_x = x,
        .down_y = y,
        .last_x = x,
        .last_y = y,
        .moved = false,
        .down_at = std::chrono::steady_clock::now(),
    };
    LogInfo << "touch down recorded" << VAR(contact) << VAR(x) << VAR(y) << VAR(pressure);
    return true;
}

bool HdcShellInput::touch_move(int contact, int x, int y, int pressure)
{
    if (!check_contact(contact)) {
        return false;
    }
    if (!pending_touch_) {
        LogError << "HdcShellInput received touch_move without touch_down" << VAR(contact) << VAR(x) << VAR(y);
        return false;
    }

    // Only the last point survives: the device moves in a straight line, so a
    // polyline collapses into a single segment between the first and last point.
    pending_touch_->last_x = x;
    pending_touch_->last_y = y;
    pending_touch_->moved = true;
    LogInfo << "touch move recorded" << VAR(contact) << VAR(x) << VAR(y) << VAR(pressure);
    return true;
}

bool HdcShellInput::touch_up(int contact)
{
    if (!check_contact(contact)) {
        return false;
    }
    if (!pending_touch_) {
        LogError << "HdcShellInput received touch_up without touch_down" << VAR(contact);
        return false;
    }

    const PendingTouch touch = *pending_touch_;
    pending_touch_.reset();

    const int64_t held = elapsed_ms(touch.down_at);

    std::string command;
    if (touch.moved) {
        // Dragged: replay the whole press-move-release in one command.
        command = std::format("uinput -T -m {} {} {} {} {}", touch.down_x, touch.down_y, touch.last_x, touch.last_y, held);
    }
    else if (held < kClickThresholdMs) {
        command = std::format("uinput -T -c {} {}", touch.down_x, touch.down_y);
    }
    else {
        // Held in place: press, wait the measured time, release at the same spot.
        command = std::format(
            "uinput -T -d {} {} -i {} -u {} {}",
            touch.down_x,
            touch.down_y,
            held,
            touch.down_x,
            touch.down_y);
    }

    LogInfo << "touch committed" << VAR(contact) << VAR(held) << VAR(command);

    // A failed commit has to surface: the gesture never happened, so reporting
    // success would make the framework believe a tap or hold went through.
    return run_ui_input(command);
}

bool HdcShellInput::click_key(int key)
{
    const int harmonyos_key = android_to_harmonyos_keycode(key);
    if (harmonyos_key < 0) {
        LogError << "Android keycode has no HarmonyOS equivalent" << VAR(key);
        return false;
    }

    LogInfo << VAR(key) << VAR(harmonyos_key);
    return run_ui_input(std::format("uitest uiInput keyEvent {}", harmonyos_key));
}

bool HdcShellInput::input_text(const std::string& text)
{
    if (text.find('\0') != std::string::npos) {
        LogError << "HarmonyOS text input rejects embedded NUL characters";
        return false;
    }

    const bool has_control_character = std::ranges::any_of(text, [](unsigned char ch) { return std::iscntrl(ch) != 0; });
    if (has_control_character) {
        LogWarn << "HarmonyOS text input contains control characters; delivery is best-effort";
    }

    // `uinput -K -t` only accepts ASCII, so text keeps using uitest to preserve
    // CJK input.
    LogInfo << VAR(text);
    return run_ui_input(std::format("uitest uiInput text {}", hdc_output::shell_quote(text)));
}

bool HdcShellInput::key_down(int key)
{
    const int harmonyos_key = android_to_harmonyos_keycode(key);
    if (harmonyos_key < 0) {
        LogError << "Android keycode has no HarmonyOS equivalent" << VAR(key);
        return false;
    }

    pending_key_ = PendingKey {
        .key = harmonyos_key,
        .down_at = std::chrono::steady_clock::now(),
    };
    LogInfo << "key down recorded" << VAR(key) << VAR(harmonyos_key);
    return true;
}

bool HdcShellInput::key_up(int key)
{
    const int harmonyos_key = android_to_harmonyos_keycode(key);
    if (harmonyos_key < 0) {
        LogError << "Android keycode has no HarmonyOS equivalent" << VAR(key);
        return false;
    }
    if (!pending_key_) {
        LogError << "HdcShellInput received key_up without key_down" << VAR(key);
        return false;
    }

    const PendingKey pending = *pending_key_;
    pending_key_.reset();

    if (pending.key != harmonyos_key) {
        // Release the key that is actually held so it cannot stay stuck.
        LogWarn << "key_up does not match the recorded key_down, releasing the recorded key" << VAR(key) << VAR(harmonyos_key)
                << VAR(pending.key);
    }

    const int64_t held = elapsed_ms(pending.down_at);
    const int64_t interval = held >= kClickThresholdMs ? held : kTapEventTimeMs;

    const std::string command = std::format("uinput -K -d {} -i {} -u {}", pending.key, interval, pending.key);
    LogInfo << "key committed" << VAR(pending.key) << VAR(held) << VAR(command);
    return run_ui_input(command);
}

MAA_CTRL_UNIT_NS_END
