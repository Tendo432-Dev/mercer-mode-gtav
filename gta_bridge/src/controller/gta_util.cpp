#include "gta_util.hpp"

#include "main.h"
#include "natives.h"

namespace bridge {

void notify(const char* text) {
    UI::_SET_NOTIFICATION_TEXT_ENTRY(const_cast<char*>("STRING"));
    UI::_ADD_TEXT_COMPONENT_STRING(const_cast<char*>(text));
    UI::_DRAW_NOTIFICATION(FALSE, TRUE);
}

}  // namespace bridge
