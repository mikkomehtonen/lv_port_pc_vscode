#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>

#include "app.h"

namespace {

struct FakeMode final : winter::DisplayMode {
    int creates = 0;
    int destroys = 0;
    int presses = 0;
    int suspends = 0;
    int resumes = 0;
    bool suspended = false;

    bool create(lv_obj_t *) override
    {
        ++creates;
        return true;
    }
    void destroy() override { ++destroys; }
    void tick() override {}
    void press() override { ++presses; }
    void set_suspended(bool value) override
    {
        if(suspended == value) return;
        suspended = value;
        if(value) ++suspends;
        else ++resumes;
    }
};

struct NightLog {
    int entries = 0;
    int exits = 0;
    bool active = false;
};

void night_callback(bool night_mode, void * context)
{
    auto * log = static_cast<NightLog *>(context);
    log->active = night_mode;
    if(night_mode) ++log->entries;
    else ++log->exits;
}

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

} /* namespace */

int main()
{
    try {
        lv_init();
        lv_display_t * display = lv_display_create(360, 360);
        expect(display != nullptr, "display creation failed");

        FakeMode first;
        FakeMode second;
        NightLog night_log;
        winter::Application application;
        application.set_night_mode_callback(night_callback, &night_log);
        expect(application.start(first, second, false), "application start failed");

        /* 999 ms is the existing short-press action; a duplicate release is
         * ignored rather than triggering a second action. */
        application.button_press(100);
        application.button_release(1099);
        application.button_release(1100);
        expect(first.presses == 1 && first.creates == 1 && !application.night_mode(),
               "short press or duplicate release was handled incorrectly");

        /* Reaching 1000 ms while held does nothing. Releasing at exactly
         * 1000 ms switches views, without also performing a short press. */
        application.button_press(2000);
        application.update(3000);
        expect(first.presses == 1 && first.creates == 1 && !application.night_mode(),
               "the 1000 ms threshold acted while the button was held");
        application.button_release(3000);
        expect(!application.night_mode() && first.destroys == 1 && second.creates == 1 &&
                   second.presses == 0,
               "1000 ms release did not only switch views");

        /* The non-blocking update enters night mode at exactly 3000 ms. The
         * complete entry gesture, including duplicate releases, is consumed. */
        application.button_press(4000);
        application.update(6999);
        expect(!application.night_mode(), "night mode started before 3000 ms");
        application.update(7000);
        expect(application.night_mode() && night_log.entries == 1 &&
                   second.suspends == 1,
               "3000 ms hold did not suspend the active view");
        application.button_release(7001);
        application.button_release(7002);
        expect(second.creates == 1 && second.presses == 0,
               "night-mode entry gesture triggered another action");

        /* A press wakes immediately, and its release is consumed too. */
        application.button_press(8000);
        expect(!application.night_mode() && night_log.exits == 1 && second.resumes == 1,
               "button press did not wake the display");
        application.button_release(8001);
        application.update(12000);
        expect(second.creates == 1 && second.presses == 0,
               "wake-up gesture triggered an unrelated action");

        application.button_press(13000);
        application.button_release(13500);
        expect(second.presses == 1, "short press did not work after waking");

        /* If a loop stalled until release, a >=3000 ms release still enters
         * night mode instead of switching views or pressing the new view. */
        application.button_press(14000);
        application.button_release(17000);
        expect(application.night_mode() && night_log.entries == 2 && second.creates == 1 &&
                   second.presses == 1,
               "stalled-loop release did not enter night mode safely");

        /* Holding after a wake-up must not immediately re-enter night mode. */
        application.button_press(18000);
        expect(!application.night_mode() && night_log.exits == 2, "second wake failed");
        application.update(21000);
        expect(!application.night_mode(), "wake-up hold re-entered night mode");
        application.button_release(21001);
        application.button_press(22000);
        application.update(25000);
        expect(application.night_mode() && night_log.entries == 3,
               "a new held gesture did not enter night mode");
        application.button_release(25001);

        /* Unsigned subtraction keeps durations correct across millis() wrap. */
        application.button_press(26000);
        application.button_release(26001);
        const uint32_t wrapped_start = std::numeric_limits<uint32_t>::max() - 500;
        application.button_press(wrapped_start);
        application.button_release(499);
        expect(!application.night_mode() && first.creates == 2,
               "wrapped press duration was calculated incorrectly");

        application.button_press(30000);
        application.update(33000);
        expect(application.night_mode(), "could not enter night mode for destroy test");
        application.destroy();
        expect(!night_log.active, "destroy left night mode active");
        lv_display_delete(display);
        lv_deinit();
        std::cout << "button state machine tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
