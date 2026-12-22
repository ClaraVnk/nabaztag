/* The relay's light (panel.h). */
#include "panel.h"

panel_state_t panel_state(bool house_up, bool rabbit_here, bool setup_cell, bool setting_up)
{
    if (setting_up)
        return PANEL_SETTING_UP;
    if (setup_cell)
        return PANEL_SETUP_CELL;
    if (!house_up)
        return PANEL_NO_HOUSE;
    return rabbit_here ? PANEL_RABBIT_HERE : PANEL_NO_RABBIT;
}

bool panel_lit(panel_state_t s, int t)
{
    switch (s) {
    case PANEL_SETTING_UP:  return (t % 10) < 8;
    case PANEL_SETUP_CELL:  return (t % 10) == 0 || (t % 10) == 2;
    case PANEL_NO_HOUSE:    return (t % 2) == 0;
    case PANEL_RABBIT_HERE: return true;
    default:                return (t % 10) == 0;
    }
}

const char *panel_words(panel_state_t s)
{
    switch (s) {
    case PANEL_SETTING_UP:  return "setting the rabbit up";
    case PANEL_SETUP_CELL:  return "set-up cell up";
    case PANEL_NO_HOUSE:    return "no house network";
    case PANEL_RABBIT_HERE: return "rabbit here";
    default:                return "house joined, no rabbit";
    }
}
