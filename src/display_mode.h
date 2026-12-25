#ifndef WINTER_DISPLAY_MODE_H
#define WINTER_DISPLAY_MODE_H

#include <lvgl.h>

namespace winter {

/* A display mode owns its objects and animation timer. The application owns
 * the shared input area and switches between modes on a long press. */
class DisplayMode {
public:
    virtual ~DisplayMode() = default;

    virtual bool create(lv_obj_t * parent) = 0;
    virtual void destroy() = 0;
    virtual void tick() = 0;
    virtual void press() = 0;
};

} /* namespace winter */

#endif /* WINTER_DISPLAY_MODE_H */
