#include <SkBitmap.h>
#include <SkCanvas.h>
#include <SkImageDecoder.h>
#include <SkImageEncoder.h>
#include <SkPaint.h>
#include <SkTypeface.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" int show_window(const void *pixelData, int widthPx, int heightPx, int sure_ms, const wchar_t *title);

#define CANVAS_WIDTH 480
#define CANVAS_HEIGHT 800

static void writeOut(SkCanvas &canvas, SkPaint &brush, const char *textStr, float x, float y, float allocSize, SkColor color)
{
    brush.setTextSize(allocSize);
    brush.setColor(color);
    canvas.drawText(textStr, strlen(textStr), x, y, brush);
}

static bool draw_image(SkCanvas &canvas, const char *file_path, const SkRect &dest)
{
    SkBitmap img;
    SkPaint brush;
    if (!SkImageDecoder::DecodeFile(file_path, &img))
        return false;
    brush.setFilterBitmap(true);
    canvas.drawBitmapRect(img, NULL, dest, &brush);
    return true;
}

int main(int argc, char **argv)
{
    static const char *iconDb[3] = {"settings", "browser", "calculator"};
    static const char *names[3] = {"Settings", "Browser", "Calculator"};
    SkBitmap screen;
    SkBitmap wallpaper;
    SkPaint brush;
    char file_path[128];
    int i;

    screen.setConfig(SkBitmap::kARGB_8888_Config, CANVAS_WIDTH, CANVAS_HEIGHT);
    if (!screen.allocPixels())
        return 1;
    screen.eraseColor(SK_ColorBLACK);
    SkCanvas canvas(screen);

    bool wallpaper_ok = SkImageDecoder::DecodeFile("/data/local/tmp/draw/wallpaper.jpg", &wallpaper);
    if (wallpaper_ok) {
        float scale = (float) CANVAS_HEIGHT / wallpaper.height();
        if ((float) CANVAS_WIDTH / wallpaper.width() > scale)
            scale = (float) CANVAS_WIDTH / wallpaper.width();
        float g = wallpaper.width() * scale, y = wallpaper.height() * scale;
        SkRect dest = SkRect::MakeXYWH((CANVAS_WIDTH - g) / 2, (CANVAS_HEIGHT - y) / 2, g, y);
        brush.setFilterBitmap(true);
        canvas.drawBitmapRect(wallpaper, NULL, dest, &brush);
    }
    printf("wallpaper=%d\n", wallpaper_ok);

    brush.setAntiAlias(true);
    SkTypeface *textItem = SkTypeface::CreateFromName("sans-serif", SkTypeface::kNormal);
    printf("yazi_tipi=%d\n", textItem != NULL);
    brush.setTypeface(textItem);
    brush.setTextAlign(SkPaint::kCenter_Align);

    brush.setColor(0xB0000000);
    canvas.drawRoundRect(SkRect::MakeXYWH(24, 56, CANVAS_WIDTH - 48, 170), 18, 18, brush);
    writeOut(canvas, brush, "Skia test", CANVAS_WIDTH / 2, 108, 34, SK_ColorWHITE);
    writeOut(canvas, brush, "This is not the home screen.", CANVAS_WIDTH / 2, 148, 22, 0xFFE0E0E0);
    writeOut(canvas, brush, "Android's drawing library on Windows.", CANVAS_WIDTH / 2, 178, 19, 0xFFE0E0E0);
    writeOut(canvas, brush, "ğüşıöç ĞÜŞİÖÇ 0123456789", CANVAS_WIDTH / 2, 210, 19, 0xFF33B5E5);

    for (i = 0; i < 3; i++) {
        float mid = CANVAS_WIDTH * (i + 0.5f) / 3;
        snprintf(file_path, sizeof(file_path), "/data/local/tmp/draw/%s.png", iconDb[i]);
        printf("%s=%d\n", iconDb[i], draw_image(canvas, file_path, SkRect::MakeXYWH(mid - 48, 600, 96, 96)));
        writeOut(canvas, brush, names[i], mid, 724, 18, SK_ColorWHITE);
    }

    printf("png=%d\n", SkImageEncoder::EncodeFile("/data/local/tmp/draw/retVal.png", screen, SkImageEncoder::kPNG_Type, 100));
    fflush(stdout);

    if (argc > 1) {
        screen.lockPixels();
        show_window(screen.getPixels(), CANVAS_WIDTH, CANVAS_HEIGHT, atoi(argv[1]) * 1000, L"AndroidPort - Skia test");
        screen.unlockPixels();
    }
    return 0;
}
