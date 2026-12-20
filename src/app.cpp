#include "app.h"

namespace winter {

bool Application::start(DisplayMode & mode)
{
    mode_ = &mode;
    return mode_->create(lv_screen_active());
}

void Application::press()
{
    if(mode_ != nullptr) mode_->press();
}

} /* namespace winter */
