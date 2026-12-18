// Draws the Prism Warden app icon (a glowing crystal) and saves it as PNG files.
// Uses raylib's image functions only, so no window is opened.
#include "raylib.h"
#include <math.h>

static void MakeIcon(int size, const char *file) {
    float s = (float)size;
    Image img = GenImageGradientLinear(size, size, 0, (Color){ 30, 18, 60, 255 }, (Color){ 6, 8, 24, 255 });
    // faint grid
    for (int i = 1; i < 8; i++) {
        int p = (int)(s * i / 8.0f);
        ImageDrawRectangle(&img, p, 0, 1, size, (Color){ 60, 70, 130, 255 });
        ImageDrawRectangle(&img, 0, p, size, 1, (Color){ 60, 70, 130, 255 });
    }
    // soft glow behind the crystal
    Vector2 c = { s * 0.5f, s * 0.5f };
    for (int r = (int)(s * 0.42f); r > 0; r -= 2) {
        float t = 1.0f - r / (s * 0.42f);
        Color g = { (unsigned char)(20 + 30 * t), (unsigned char)(40 + 120 * t), (unsigned char)(80 + 140 * t), 255 };
        ImageDrawCircleV(&img, c, r, g);
    }
    // crystal: 4 facets of a diamond
    Vector2 top = { c.x, s * 0.14f }, bottom = { c.x, s * 0.86f };
    Vector2 left = { s * 0.28f, s * 0.46f }, right = { s * 0.72f, s * 0.46f }, mid = { c.x, s * 0.46f };
    ImageDrawTriangle(&img, top, left, mid, (Color){ 170, 245, 255, 255 });
    ImageDrawTriangle(&img, top, mid, right, (Color){ 90, 210, 245, 255 });
    ImageDrawTriangle(&img, left, bottom, mid, (Color){ 60, 160, 220, 255 });
    ImageDrawTriangle(&img, mid, bottom, right, (Color){ 30, 110, 180, 255 });
    // ring
    for (int k = 0; k < 360; k += 2) {
        float a = k * DEG2RAD;
        Vector2 p = { c.x + cosf(a) * s * 0.36f, c.y + sinf(a) * s * 0.11f + s * 0.02f };
        if (sinf(a) < 0 && fabsf(p.x - c.x) < s * 0.2f) continue;   // ring passes behind the crystal
        ImageDrawCircleV(&img, p, (int)(s * 0.012f) + 1, (Color){ 255, 215, 120, 255 });
    }
    ExportImage(img, file);
    UnloadImage(img);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    MakeIcon(180, TextFormat("%s/icon-180.png", dir));
    MakeIcon(512, TextFormat("%s/icon-512.png", dir));
    return 0;
}
