// The smallest native app: a line of text, and pad 1 green while it is open.
#include "crosspad_plugin.h"

#include "crosspad/app/AppRegistry.hpp"
#include "crosspad/pad/PadManager.hpp"

static lv_obj_t* create(lv_obj_t* parent, App*)
{
    lv_obj_t* root = lv_obj_create(parent);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_t* label = lv_label_create(root);
    lv_label_set_text_fmt(label, "Hello from a library, one of %u apps",
                          static_cast<unsigned>(crosspad::AppRegistry::getInstance().getAppCount()));
    lv_obj_center(label);
    crosspad::getPadManager().setPadColor(0, 0, 255, 0);
    return root;
}

static void destroy(lv_obj_t* root)
{
    crosspad::getPadManager().clearPadColor(0);
    if (root) lv_obj_delete_async(root);
}

CROSSPAD_PLUGIN(create, destroy)
