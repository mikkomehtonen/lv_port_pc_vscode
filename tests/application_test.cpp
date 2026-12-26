#include <iostream>
#include <stdexcept>

#include "app.h"

namespace {

struct FakeMode final : winter::DisplayMode {
    int creates = 0;
    int destroys = 0;
    bool create(lv_obj_t *) override
    {
        ++creates;
        return true;
    }
    void destroy() override { ++destroys; }
    void tick() override {}
    void press() override {}
    void set_suspended(bool) override {}
};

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
        winter::Application application;
        expect(application.start(first, second), "initial start failed");
        application.destroy();
        expect(first.destroys == 1 && second.destroys == 1,
               "explicit destroy did not destroy both modes");

        expect(application.start(first, second), "restart after explicit destroy failed");
        expect(first.creates == 2, "restart did not recreate the first mode");
        lv_obj_delete(lv_screen_active());
        expect(first.destroys == 2 && second.destroys == 2,
               "screen deletion did not destroy modes");
        lv_obj_t * replacement = lv_obj_create(nullptr);
        lv_screen_load(replacement);
        expect(application.start(first, second), "restart on the same display failed");
        application.destroy();
        lv_display_delete(display);

        display = lv_display_create(360, 360);
        expect(display != nullptr, "second display creation failed");
        expect(application.start(first, second), "restart after screen deletion failed");
        lv_display_delete(display);
        expect(first.destroys == 4 && second.destroys == 4,
               "display deletion did not destroy modes");

        display = lv_display_create(360, 360);
        expect(display != nullptr, "third display creation failed");
        expect(application.start(first, second), "restart after display deletion failed");
        application.destroy();
        lv_display_delete(display);

        display = lv_display_create(360, 360);
        expect(display != nullptr, "third display creation failed");
        FakeMode first_three;
        FakeMode second_three;
        FakeMode third;
        winter::Application multiple_modes;
        expect(multiple_modes.start(first_three, second_three, third), "three-mode start failed");
        expect(multiple_modes.switch_view() && second_three.creates == 1,
               "three-mode cycle did not select the second view");
        expect(multiple_modes.switch_view() && third.creates == 1,
               "three-mode cycle did not select the third view");
        expect(multiple_modes.switch_view() && first_three.creates == 2,
               "three-mode cycle did not return to the first view");
        multiple_modes.destroy();
        lv_display_delete(display);
        lv_deinit();
        std::cout << "application lifecycle tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
