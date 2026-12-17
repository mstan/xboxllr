// Host output geometry from the pinned recomp-presentation-core. The D3D
// renderer keeps its swap chain, scene targets and resolve pass; only the
// rectangle policy (centred aspect fit, window sizing) is shared.
#include <retro_presentation/layout.hpp>
#include <cstdint>

namespace {
constexpr unsigned kMaxExtent = 1u << 30;
bool usable(unsigned value) { return value && value <= kMaxExtent; }
}

// The renderer's present-time fit: the largest centred rectangle with the
// shape's aspect inside a back buffer. A degenerate shape uses the buffer.
extern "C" void pilot_d3d_display_fit(unsigned shape_w, unsigned shape_h,
                                      unsigned buffer_w, unsigned buffer_h,
                                      unsigned rect[4]) {
    rect[0] = rect[1] = 0;
    rect[2] = buffer_w;
    rect[3] = buffer_h;
    if (!usable(shape_w) || !usable(shape_h) || !usable(buffer_w) || !usable(buffer_h)) return;
    const auto layout = retro::presentation::compute_adaptive_presentation_layout(
        int(buffer_w), int(buffer_h), int(shape_w), int(shape_h));
    if (layout.width <= 0 || layout.height <= 0) return;
    rect[0] = unsigned(layout.x);
    rect[1] = unsigned(layout.y);
    rect[2] = unsigned(layout.width);
    rect[3] = unsigned(layout.height);
}

// Initial window client: keep the requested size when it fits the work area,
// otherwise the largest same-aspect size that does.
extern "C" void pilot_window_client_fit(unsigned area_w, unsigned area_h,
                                        unsigned* width, unsigned* height) {
    if (!width || !height || !usable(*width) || !usable(*height) ||
        !usable(area_w) || !usable(area_h) || (*width <= area_w && *height <= area_h)) return;
    const auto layout = retro::presentation::compute_adaptive_presentation_layout(
        int(area_w), int(area_h), int(*width), int(*height));
    if (layout.width <= 0 || layout.height <= 0) return;
    *width = unsigned(layout.width);
    *height = unsigned(layout.height);
}
