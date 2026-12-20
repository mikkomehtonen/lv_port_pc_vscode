#ifndef WINTER_APPLICATION_H
#define WINTER_APPLICATION_H

#include "display_mode.h"

namespace winter {

class Application {
public:
    bool start(DisplayMode & mode);
    void press();

private:
    DisplayMode * mode_ = nullptr;
};

} /* namespace winter */

#endif /* WINTER_APPLICATION_H */
