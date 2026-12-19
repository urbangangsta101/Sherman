#include <windows.h>
#include <stdio.h>
int main(int argc, char** argv) {
    FILE* f = fopen(argc > 1 ? argv[1] : "gdiref.txt", "w");
    LOGFONTA lf = {0}; lf.lfHeight = -11; lf.lfWeight = 500; strcpy(lf.lfFaceName, "Arial");
    HFONT font = CreateFontIndirectA(&lf);
    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    HGDIOBJ of = SelectObject(dc, font);
    TEXTMETRICA tm; GetTextMetricsA(dc, &tm);
    fprintf(f, "tm height %ld ascent %ld descent %ld avechar %ld maxchar %ld\n", tm.tmHeight, tm.tmAscent, tm.tmDescent, tm.tmAveCharWidth, tm.tmMaxCharWidth);
    for (int c = 0; c < 256; c++) {
        char s[2] = { (char)c, 0 };
        RECT r = {0, 0, 0, 0};
        int h = DrawTextA(dc, s, -1, &r, DT_CALCRECT | DT_SINGLELINE);
        int w = r.right; int bw = w > 0 ? w : 1;
        BITMAPINFO bi = {0}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = bw; bi.bmiHeader.biHeight = -12;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24;
        void* bits; HBITMAP b = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        HGDIOBJ ob = SelectObject(dc, b);
        int stride = (bw * 3 + 3) & ~3;
        memset(bits, 0, stride * 12);
        SetBkColor(dc, RGB(255, 0, 255)); SetTextColor(dc, RGB(255, 255, 0));
        RECT d = {0, 0, w, 12};
        DrawTextA(dc, s, -1, &d, DT_SINGLELINE);
        GdiFlush();
        fprintf(f, "char %d w %d h %ld %d\n", c, w, r.bottom, h);
        for (int y = 0; y < 12; y++) {
            for (int x = 0; x < bw; x++) { unsigned char* p = (unsigned char*)bits + y * stride + x * 3;
                unsigned v = p[2] << 16 | p[1] << 8 | p[0];
                fputc(v == 0xff00ff ? '.' : v == 0xffff00 ? '#' : v == 0 ? ' ' : '?', f); }
            fputc('\n', f);
        }
        SelectObject(dc, ob); DeleteObject(b);
    }
    fclose(f);
    return 0;
}
