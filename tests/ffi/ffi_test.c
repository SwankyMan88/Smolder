// A small DLL for testing Smolder's extern calls: every kind of argument
// and result. Built by build.bat into lib/ffi_test.dll.
#include <string.h>
#include <stdint.h>

#define API __declspec(dllexport)

typedef struct { unsigned char r, g, b, a; } Color;           // 4 bytes: in a register
typedef struct { float x, y; } Vec2;                           // 8 bytes: in a register
typedef struct { float x, y, w, h; } Rect;                     // 16 bytes: by address
typedef struct { unsigned int id; int w, h, mips, format; } Tex; // 20 bytes: by address
typedef struct { Vec2 offset; Vec2 target; float rot, zoom; } Cam; // nested

API int add_i32(int a, int b) { return a + b; }
API int neg_i32(int a) { return -a; }                          // sign must survive
API unsigned char low_byte(int a) { return (unsigned char)a; }
API short to_i16(int a) { return (short)a; }
API unsigned int big_u32(void) { return 4000000000u; }
API int64_t add_i64(int64_t a, int64_t b) { return a + b; }
API _Bool is_even(int a) { return a % 2 == 0; }
API double half(double x) { return x / 2; }
API float scale_f32(float x, float s) { return x * s; }
API double mixed(int a, double b, float c, int d) { return a + b + c + d; }
API int64_t seven(int a, int b, int c, int d, int e, int f, int g) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g;
}
API double float_stack(double a, double b, double c, double d, double e, float f) {
    return a + b + c + d + e + f;
}
API int text_len(const char* s) { return (int)strlen(s); }
API const char* greeting(void) { return "hello from C"; }

API Color make_color(int r, int g, int b) { Color c = {(unsigned char)r, (unsigned char)g, (unsigned char)b, 255}; return c; }
API int color_sum(Color c) { return c.r + c.g + c.b + c.a; }
API Color brighter(Color c, int n) { c.r += n; c.g += n; c.b += n; return c; }
API Vec2 vec2(float x, float y) { Vec2 v = {x, y}; return v; }
API float vec2_len2(Vec2 v) { return v.x * v.x + v.y * v.y; }
API Rect grow(Rect r, float by) { r.x -= by; r.y -= by; r.w += 2 * by; r.h += 2 * by; return r; }
API float rect_area(Rect r) { return r.w * r.h; }
API Tex load_tex(int w, int h) { Tex t = {77, w, h, 1, 7}; return t; }
API int tex_pixels(Tex t) { return t.w * t.h + (int)t.id; }
API float cam_check(Cam c) { return c.offset.x + c.offset.y + c.target.x + c.target.y + c.rot + c.zoom; }
