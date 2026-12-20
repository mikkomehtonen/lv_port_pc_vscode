#ifndef WINTER_DISPLAY_MODE_H
#define WINTER_DISPLAY_MODE_H

#include "lvgl/lvgl.h"

namespace winter {

/* A display mode owns its objects and animation timer. The application only
 * forwards the physical-button event to the active mode. */
class DisplayMode {
public:
    virtual ~DisplayMode() = default;

    virtual bool create(lv_obj_t * parent) = 0;
    virtual void tick() = 0;
    virtual void press() = 0;
};

} /* namespace winter */

#endif /* WINTER_DISPLAY_MODE_H */
