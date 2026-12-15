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

// ---- callbacks: C calling Smolder functions ----

typedef int (*IntOp)(int, int);
API int apply_int(IntOp f, int a, int b) { return f(a, b); }

typedef double (*MixOp)(double, float, int64_t);
API double apply_mix(MixOp f) { return f(1.5, 0.25f, 10); }

typedef float (*F32Op)(float);
API float apply_f32(F32Op f, float x) { return f(x) + 1; }

// Small C types: Smolder must cut each one to its size.
typedef int (*Small)(unsigned char, signed char, unsigned short, short, _Bool);
API int apply_small(Small f) { return f(250, -3, 65000, -300, 1); }

// Eight arguments, like OpenGL's debug message callback: most on the
// stack, a string, a pointer back to the caller's data and a float.
typedef void (*Report)(unsigned src, unsigned type, unsigned id, unsigned sev,
                       int len, const char* msg, void* user, float f);
API void report(Report f, void* user) { f(1, 2, 3, 4, 5, "hello", user, 2.5f); }

// Kept and called later, like a window procedure.
static IntOp saved;
API void set_handler(IntOp f) { saved = f; }
API int fire(int a, int b) { return saved ? saved(a, b) : -1; }

// C calls Smolder, which calls C again.
typedef int64_t (*Deep)(int64_t);
API int64_t twice(Deep f, int64_t n) { return f(f(n)); }

// ---- C function pointers handed to Smolder (like wglGetProcAddress) ----

static int c_mul(int a, int b) { return a * b; }
static double c_mix(double a, float b, int64_t c) { return a * 100 + b * 10 + (double)c; }
static int64_t c_eight(int a, int b, int c, int d, int e, int f, int g, int h) {
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h;
}
static const char* c_name(int i) { return i == 0 ? "zero" : "other"; }
static int c_len(const char* s) { return (int)strlen(s); }
static void c_store(int64_t* p) { *p = 1234; }
static Rect c_grow(Rect r, float by) { return grow(r, by); }
static Color c_color(int r) { return make_color(r, r + 1, r + 2); }
static unsigned char c_byte(int a) { return (unsigned char)a; }
static int c_call(IntOp f) { return f(6, 7); }

API void* get_proc(const char* name) {
    static const struct { const char* name; void* fn; } procs[] = {
        {"mul", (void*)c_mul}, {"mix", (void*)c_mix}, {"eight", (void*)c_eight},
        {"name", (void*)c_name}, {"len", (void*)c_len}, {"store", (void*)c_store},
        {"grow", (void*)c_grow}, {"color", (void*)c_color}, {"byte", (void*)c_byte},
        {"call", (void*)c_call},
    };
    for (unsigned i = 0; i < sizeof procs / sizeof procs[0]; i++)
        if (strcmp(procs[i].name, name) == 0) return procs[i].fn;
    return 0;
}
