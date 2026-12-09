// Built only by the private recipe, against the numbered renderer snapshot.
#include "game_runtime.cpp"
#include "forge_visual_png.hpp"
#include "port.h"

// The caller holds the report pause. The worker and the GPU have drained.
// Reject a stale target when no valid presentation started in this action window.
bool sm64ds_forge_lcd_pair(unsigned level, const char* action, std::uint64_t since,
                           std::uint64_t& frame) {
    const auto& history = worker->timeline;
    if (!history.size()) return false;
    const auto& last = history.at(history.size()-1);
    if (last.error || last.start < since) return false;
    frame = last.frame;
    const char* temps[] = {FT_ROOT "/visual-top.tmp", FT_ROOT "/visual-bottom.tmp"};
    char paths[2][128];
    auto* pixels = static_cast<std::uint8_t*>(linearMemAlign(400 * 240 * 3, 128));
    if (!pixels) return false;
    bool ok = true;
    for (unsigned i = 0; i < 2 && ok; ++i) {
        const auto screen = i ? Screen::bottom : Screen::top;
        const unsigned width = screen_width(screen);
        const int n = std::snprintf(paths[i], sizeof paths[i], FT_OUTPUT "/lcd-%02u-%s-%s.png",
                                    level, action, i ? "bottom" : "top");
        ok = n > 0 && unsigned(n) < sizeof paths[i] &&
             runtime->renderer.capture_rgb8(screen, pixels, width * 240 * 3) == Error::none &&
             sm64ds::forge::write_lcd_png(temps[i], pixels, width);
    }
    linearFree(pixels);
    if (ok && (ok = std::rename(temps[0], paths[0]) == 0)) {
        ok = std::rename(temps[1], paths[1]) == 0;
        if (!ok) std::remove(paths[0]);
    }
    for (auto path : temps) std::remove(path);
    return ok;
}
