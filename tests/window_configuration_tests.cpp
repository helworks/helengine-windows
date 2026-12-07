#include "platform/windows/win32/win32_activity_tracker.hpp"
#include <stdexcept>
#include <iostream>
#include <string>
#include "platform/windows/win32/win32_additional_window_settings.hpp"
#include "platform/windows/win32/win32_command_line_options.hpp"
#include "platform/windows/win32/win32_input_replay.hpp"

namespace helengine::windows {
    /// Exercises actual native configuration parsing without opening windows or graphics devices.
    class WindowConfigurationTests {
    public:
        /// Verifies real notification coalescing without opening a window or changing system preferences.
        static void TestPreferenceNotifications() {
            Win32ActivityTracker tracker;
            if (tracker.ConsumeUiPreferencesChange()) throw std::runtime_error("Idle tracker fabricated a settings event.");
            tracker.ObserveMessage(WM_MOUSEMOVE);
            tracker.ObserveMessage(WM_SIZE);
            if (tracker.ConsumeUiPreferencesChange()) throw std::runtime_error("Ordinary input invalidated OS preferences.");
            tracker.ObserveMessage(WM_SETTINGCHANGE);
            tracker.ObserveMessage(WM_THEMECHANGED);
            if (!tracker.ConsumeUiPreferencesChange() || tracker.ConsumeUiPreferencesChange()) throw std::runtime_error("Settings notifications were not coalesced.");
            tracker.ObserveMessage(WM_THEMECHANGED);
            tracker.ObserveMessage(WM_DPICHANGED);
            if (!tracker.ConsumeDisplayChange() || !tracker.ConsumeUiPreferencesChange()) throw std::runtime_error("Display and preference notifications consumed each other.");
        }
        /// Runs positive, malformed, duplicate and range-validation cases against the production parsers.
        static void Run() {
            TestPreferenceNotifications();
            TestMultisampling();
            TestInputReplay();
            TestPeriodicCapture();
            Win32AdditionalWindowSettings normal = Win32AdditionalWindowSettings::Parse("preview,normal,-640,25,640,360");
            if (normal.GetTag() != "preview" || normal.GetMode() != Win32WindowMode::Normal || normal.GetLeft() != -640
                || normal.GetTop() != 25 || normal.GetWidth() != 640 || normal.GetHeight() != 360) {
                throw std::runtime_error("Normal window configuration was not preserved.");
            }
            Win32AdditionalWindowSettings overlay = Win32AdditionalWindowSettings::Parse("glass,overlay,0,0,800,600");
            if (overlay.GetMode() != Win32WindowMode::Overlay || overlay.GetWidth() != 800) {
                throw std::runtime_error("Overlay window configuration was not preserved.");
            }
            Win32AdditionalWindowSettings desktop = Win32AdditionalWindowSettings::Parse("wallpaper,desktop,-1920,0,1920,1080");
            if (desktop.GetMode() != Win32WindowMode::Desktop || desktop.GetLeft() != -1920) {
                throw std::runtime_error("Desktop window configuration was not preserved.");
            }
            wchar_t desktopExecutable[] = L"player.exe";
            wchar_t desktopFlag[] = L"--window-mode";
            wchar_t desktopMode[] = L"desktop";
            wchar_t* desktopArguments[] = { desktopExecutable, desktopFlag, desktopMode };
            if (Win32CommandLineOptions::Parse(3, desktopArguments).GetWindowMode() != Win32WindowMode::Desktop) {
                throw std::runtime_error("Primary desktop mode was not parsed.");
            }
            const char* invalid[] = { "", "main,normal,0,0,640,360", "../escape,normal,0,0,640,360",
                "a,desktop,2147483647,0,640,360", "a,desktop,0,2147483647,640,360",
                "a,other,0,0,640,360", "a,normal,0,0,0,360", "a,normal,0,0,-1,360",
                "a,normal,0,0,16385,360", "a,normal,0,0,640,0", "a,normal,0,0,640,360,extra",
                "a,normal,0,0,640", "a,normal,x,0,640,360", "a,normal,2147483648,0,640,360",
                "a,normal,0,0,640px,360", "a space,normal,0,0,640,360" };
            for (const char* value : invalid) { ExpectInvalid(value); }
            wchar_t executable[] = L"player.exe";
            wchar_t flag[] = L"--window";
            wchar_t first[] = L"preview,normal,20,20,640,360";
            wchar_t second[] = L"glass,overlay,0,0,640,360";
            wchar_t* arguments[] = { executable, flag, first, flag, second };
            Win32CommandLineOptions options = Win32CommandLineOptions::Parse(5, arguments);
            if (options.GetAdditionalWindows().size() != 2 || options.HasIgnoredArguments()) {
                throw std::runtime_error("Repeated --window flags must be parsed as two views.");
            }
            wchar_t* duplicate[] = { executable, flag, first, flag, first };
            bool rejected = false;
            try { Win32CommandLineOptions::Parse(5, duplicate); }
            catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("Duplicate tags were accepted."); }
            wchar_t caseVariant[] = L"Preview,normal,0,0,640,360";
            wchar_t* caseDuplicate[] = { executable, flag, first, flag, caseVariant };
            rejected = false;
            try { Win32CommandLineOptions::Parse(5, caseDuplicate); }
            catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("Tags differing only by case could overwrite capture files."); }
            wchar_t* missing[] = { executable, flag };
            rejected = false;
            try { Win32CommandLineOptions::Parse(2, missing); }
            catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("Missing --window value was accepted."); }
            wchar_t* defaults[] = { executable };
            if (!Win32CommandLineOptions::Parse(1, defaults).GetAdditionalWindows().empty()) {
                throw std::runtime_error("The default path gained additional views.");
            }
        }
    private:
        /// Requests explicit engine MSAA without changing old configurations or silently accepting invalid sample counts.
        static void TestMultisampling() {
            Win32AdditionalWindowSettings glass = Win32AdditionalWindowSettings::Parse("glass,overlay,0,0,800,600,4");
            if (glass.GetSampleCount() != 4 || glass.GetMode() != Win32WindowMode::Overlay) { throw std::runtime_error("MSAA changed the output mode."); }
            wchar_t executable[] = L"player.exe";
            wchar_t flag[] = L"--msaa";
            wchar_t four[] = L"4";
            wchar_t* arguments[] = { executable, flag, four };
            if (Win32CommandLineOptions::Parse(3, arguments).HasIgnoredArguments() || Win32CommandLineOptions::Parse(3, arguments).GetSampleCount() != 4) { throw std::runtime_error("Primary MSAA configuration was ignored."); }
            if (Win32AdditionalWindowSettings::Parse("plain,normal,0,0,800,600").GetSampleCount() != 1
                || Win32AdditionalWindowSettings::Parse("plain,normal,0,0,800,600,1").GetSampleCount() != 1
                || Win32CommandLineOptions::Parse(1, arguments).GetSampleCount() != 1) { throw std::runtime_error("Existing single-sample defaults changed."); }
            const wchar_t* invalidSamples[] = { L"0", L"2", L"3", L"8", L"4x", L"", L"-1" };
            for (const wchar_t* value : invalidSamples) {
                wchar_t* bad[] = { executable, flag, const_cast<wchar_t*>(value) };
                bool rejected = false;
                try { Win32CommandLineOptions::Parse(3, bad); } catch (const std::invalid_argument&) { rejected = true; }
                if (!rejected) { throw std::runtime_error("Invalid primary sample count accepted."); }
            }
            wchar_t* duplicate[] = { executable, flag, four, flag, four };
            bool rejected = false;
            try { Win32CommandLineOptions::Parse(5, duplicate); } catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("Duplicate --msaa accepted."); }
            rejected = false;
            try { Win32CommandLineOptions::Parse(2, arguments); } catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("Missing --msaa argument accepted."); }
            const char* invalid[] = { "glass,overlay,0,0,800,600,0", "glass,overlay,0,0,800,600,2",
                "glass,overlay,0,0,800,600,8", "glass,overlay,0,0,800,600,", "glass,overlay,0,0,800,600,4,1" };
            for (const char* value : invalid) { ExpectInvalid(value); }
        }
        /// Checks exact press/hold/release timing and rejects malformed or ambiguous capture recordings.
        static void TestInputReplay() {
            Win32InputReplay replay;
            if (replay.IsEnabled()) { throw std::runtime_error("Replay unexpectedly owns the default keyboard."); }
            std::istringstream input("# frame then held Win32 key codes\n0\n2 68\n4 65 32\n5\n");
            replay.Load(input);
            if (!replay.IsEnabled() || !replay.NextKeys().empty() || !replay.NextKeys().empty()
                || replay.NextKeys() != std::vector<int>{68} || replay.NextKeys() != std::vector<int>{68}
                || replay.NextKeys() != std::vector<int>({65,32}) || !replay.NextKeys().empty() || !replay.NextKeys().empty()) {
                throw std::runtime_error("Recorded keyboard snapshots were not applied to the exact requested frames.");
            }
            const char* invalid[] = { "", "-1 65", "0 256", "0 0", "0 65 65", "2 65\n1", "0\n0 65", "0 nope", "1000001 65" };
            for (const char* text : invalid) {
                Win32InputReplay bad;
                std::istringstream stream(text);
                bool rejected = false;
                try { bad.Load(stream); } catch (const std::invalid_argument&) { rejected = true; }
                if (!rejected) { throw std::runtime_error("Malformed input recording was accepted."); }
            }
        }

        /// Checks numbered capture cadence, original final-frame compatibility, and invalid interval rejection.
        static void TestPeriodicCapture() {
            wchar_t executable[] = L"player.exe";
            wchar_t frames[] = L"--frames";
            wchar_t count[] = L"13";
            wchar_t capture[] = L"--capture";
            wchar_t path[] = L"gameplay.bmp";
            wchar_t every[] = L"--capture-every";
            wchar_t interval[] = L"6";
            wchar_t* arguments[] = { executable, frames, count, capture, path, every, interval };
            Win32CommandLineOptions periodic = Win32CommandLineOptions::Parse(7, arguments);
            if (!periodic.ShouldCaptureFrame(0) || periodic.ShouldCaptureFrame(1) || !periodic.ShouldCaptureFrame(6)
                || !periodic.ShouldCaptureFrame(12) || periodic.ShouldCaptureFrame(13)
                || periodic.GetCapturePathForFrame(12) != L"gameplay-000002.bmp") {
                throw std::runtime_error("Periodic capture cadence or numbering was incorrect.");
            }
            Win32CommandLineOptions single = Win32CommandLineOptions::Parse(5, arguments);
            if (single.ShouldCaptureFrame(0) || !single.ShouldCaptureFrame(12) || single.GetCapturePathForFrame(12) != path) {
                throw std::runtime_error("Single final-frame capture behavior changed.");
            }
            wchar_t* missing[] = { executable, every, interval };
            bool rejected = false;
            try { Win32CommandLineOptions::Parse(3, missing); } catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("A periodic capture without a destination was accepted."); }
            wchar_t zero[] = L"0";
            arguments[6] = zero;
            rejected = false;
            try { Win32CommandLineOptions::Parse(7, arguments); } catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("A zero capture interval was accepted."); }
        }

        /// Requires invalid secondary configurations to fail before any native window is created.
        static void ExpectInvalid(const std::string& value) {
            bool rejected = false;
            try { Win32AdditionalWindowSettings::Parse(value); }
            catch (const std::invalid_argument&) { rejected = true; }
            if (!rejected) { throw std::runtime_error("Invalid window configuration accepted: " + value); }
        }
    };
}

/// Runs native behavioral parsing checks and reports any failure as a nonzero exit.
int main() {
    try { helengine::windows::WindowConfigurationTests::Run(); std::cout << "PASS native window configuration tests\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
