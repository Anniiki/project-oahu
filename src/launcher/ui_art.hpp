#pragma once

// Drawings of the launcher's window: the logo and the two backgrounds of the
// project, the Earth seen from space. Our own pictures, nothing from the game.

#include <windows.h>

#include <d2d1.h>
#include <wrl/client.h>

namespace tdur::launcher {

// A picture kept at one width for one target.
struct Picture {
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    UINT width = 0;
};
// Cleared with every new target.
struct Pictures {
    Picture earth, space;
};

// The Pacific and the islands, cut to a rounded rectangle.
void draw_earth(ID2D1Factory* factory, ID2D1RenderTarget* target,
                Pictures& pictures, D2D1_RECT_F area, float radius);
// The stars, and the Earth rising at the bottom, behind a whole window.
void draw_space(ID2D1RenderTarget* target, Pictures& pictures,
                D2D1_RECT_F area);
// The logo of the project, from the icon of the program.
void draw_mark(ID2D1RenderTarget* target, D2D1_RECT_F area);
// The ground of the rail and its blue edge.
void draw_rail_light(ID2D1RenderTarget* target, D2D1_RECT_F area);

} // namespace tdur::launcher
