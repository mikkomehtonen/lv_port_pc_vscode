#ifndef WINTER_APPLICATION_H
#define WINTER_APPLICATION_H

#include "display_mode.h"

namespace winter {

class Application {
public:
    bool start(DisplayMode & mode, bool round_screen = true);
    void press();

private:
    DisplayMode * mode_ = nullptr;
    bool screen_callback_registered_ = false;
};

} /* namespace winter */

#endif /* WINTER_APPLICATION_H */
