/*
 * Hill Climb Racing 2 (fan homebrew) - nucleo portatil em C99.
 * Fisica propria (carro com suspensao por raycast + terreno procedural),
 * renderizador por software em 640x360. Sem dependencias alem de libm.
 *
 * Mundo: y cresce para baixo. Angulo positivo = sentido horario na tela.
 */
#include "game.h"
#include "assets.h"
#include <math.h>
#include <string.h>

#define PI 3.14159265f

/* ---------------------------------------------------------------- tuning */
#define GRAV        520.0f
#define SUB_DT      (1.0f / 180.0f)
#define CAR_MASS    1.0f
#define CAR_INERTIA 2300.0f
#define WHEEL_R     17.0f
#define SUSP_MAX    20.0f
#define SUSP_K      62.0f
#define SUSP_C      6.5f
#define BUMP_K      320.0f
#define DRIVE_F     330.0f
#define BRAKE_F     250.0f
#define MAX_SPEED   640.0f
#define REV_SPEED   160.0f
#define TORQUE_AIR  8200.0f
#define TORQUE_GND  1100.0f
#define FUEL_MAX    100.0f

enum { ST_TITLE, ST_PLAY, ST_OVER };

typedef struct { float x, y; } V2;

typedef struct {
    float lx, ly;    /* ponto de fixacao da suspensao (local) */
    float spin, spinw;
    float comp;      /* compressao atual */
    int   contact;
} Wheel;

static struct {
    V2 p, v;
    float a, w;
    Wheel wh[2];
    float fuel;
    int coins;
    float maxx;
    int alive;
    int fuel_out;
    float dead_t, stall_t;
    const char *reason;
} car;

static int   g_state = ST_TITLE;
static float g_time;
static float cam_x, cam_y;
static int   best_m;
static uint8_t coin_taken[8192];
static uint8_t fuel_taken[128];
static float coin_flash[8192];

/* ---------------------------------------------------------------- terreno */
static float terrain_h(float x)
{
    float t = x / 9000.0f;
    if (t > 1.0f) t = 1.0f;
    float amp = 32.0f + 48.0f * t;
    float r = (x - 520.0f) / 900.0f;
    if (r < 0) r = 0;
    if (r > 1) r = 1;
    r = r * r * (3.0f - 2.0f * r);
    float h = amp * sinf(x * 0.0085f) + amp * 0.32f * sinf(x * 0.0213f + 1.3f) +
              5.0f * sinf(x * 0.052f + 0.7f);
    return 320.0f - h * r;
}

static void terrain_frame(float x, V2 *n, V2 *t)
{
    float s = (terrain_h(x + 1.0f) - terrain_h(x - 1.0f)) * 0.5f;
    float l = sqrtf(1.0f + s * s);
    n->x = s / l;  n->y = -1.0f / l;   /* normal apontando para cima */
    t->x = 1.0f / l; t->y = s / l;
}

/* --------------------------------------------------- coletaveis (hash) */
static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}

#define COIN_SPACING 54.0f
#define COIN_COUNT   8192

static int coin_at(int i, float *x, float *y, int *value)
{
    if (i < 0 || i >= COIN_COUNT) return 0;
    uint32_t g = (uint32_t)(i / 7);
    uint32_t hg = hash32(g * 2654435761U + 17);
    if (hg % 100 >= 60) return 0;
    uint32_t hv = (hg >> 8) % 100;
    *value = hv < 62 ? 5 : hv < 86 ? 10 : hv < 96 ? 25 : 50;
    float px = 700.0f + (float)i * COIN_SPACING;
    float k = (float)(i % 7) / 6.0f;
    *x = px;
    *y = terrain_h(px) - 52.0f - 26.0f * sinf(k * PI);
    return 1;
}

static int fuel_at(int j, float *x, float *y)
{
    if (j < 0 || j >= 128) return 0;
    float px = 1700.0f + (float)j * 2500.0f + (float)(hash32((uint32_t)j + 99) % 700);
    *x = px;
    *y = terrain_h(px) - 46.0f;
    return 1;
}

/* ---------------------------------------------------------------- fisica */
static V2 rotv(float lx, float ly)
{
    float c = cosf(car.a), s = sinf(car.a);
    V2 r = { c * lx - s * ly, s * lx + c * ly };
    return r;
}

static V2 point_vel(V2 r)
{
    V2 v = { car.v.x - car.w * r.y, car.v.y + car.w * r.x };
    return v;
}

static void apply_force(V2 r, V2 f, float dt)
{
    car.v.x += f.x / CAR_MASS * dt;
    car.v.y += f.y / CAR_MASS * dt;
    car.w += (r.x * f.y - r.y * f.x) / CAR_INERTIA * dt;
}

static void apply_impulse(V2 r, V2 j)
{
    car.v.x += j.x / CAR_MASS;
    car.v.y += j.y / CAR_MASS;
    car.w += (r.x * j.y - r.y * j.x) / CAR_INERTIA;
}

/* pontos rigidos da carroceria */
static const float body_pts[][2] = {
    { -58, 12 }, { 56, 10 }, { -34, -18 }, { 36, -14 }, { 0, -20 }
};
#define HEAD_LX (-6.0f)
#define HEAD_LY (-36.0f)
#define HEAD_R  9.0f

static void collide_body(void)
{
    for (unsigned i = 0; i < sizeof body_pts / sizeof body_pts[0]; i++) {
        V2 r = rotv(body_pts[i][0], body_pts[i][1]);
        V2 P = { car.p.x + r.x, car.p.y + r.y };
        float gy = terrain_h(P.x);
        if (P.y <= gy) continue;
        V2 n, t;
        terrain_frame(P.x, &n, &t);
        float depth = (P.y - gy) * (-n.y);
        car.p.x += n.x * depth;
        car.p.y += n.y * depth;
        V2 vp = point_vel(r);
        float vn = vp.x * n.x + vp.y * n.y;
        if (vn < 0) {
            float rn = r.x * n.y - r.y * n.x;
            float jn = -(1.15f) * vn / (1.0f / CAR_MASS + rn * rn / CAR_INERTIA);
            V2 J = { n.x * jn, n.y * jn };
            apply_impulse(r, J);
            vp = point_vel(r);
            float vt = vp.x * t.x + vp.y * t.y;
            float rt = r.x * t.y - r.y * t.x;
            float jt = -vt / (1.0f / CAR_MASS + rt * rt / CAR_INERTIA);
            float lim = 0.5f * jn;
            if (jt > lim) jt = lim;
            if (jt < -lim) jt = -lim;
            V2 Jt = { t.x * jt, t.y * jt };
            apply_impulse(r, Jt);
        }
    }
    /* cabeca: tocou o chao = fim */
    V2 hr = rotv(HEAD_LX, HEAD_LY);
    V2 H = { car.p.x + hr.x, car.p.y + hr.y };
    if (car.alive && terrain_h(H.x) - H.y < HEAD_R) {
        car.alive = 0;
        car.reason = "YOU FLIPPED";
    }
}

static void physics_step(float dt, const Input *in)
{
    int can = car.alive && car.fuel > 0.0f;
    int gas = can && in->gas;
    int brake = can && in->brake;
    int any_contact = 0;

    car.v.y += GRAV * dt;

    for (int i = 0; i < 2; i++) {
        Wheel *w = &car.wh[i];
        V2 r = rotv(w->lx, w->ly);
        V2 A = { car.p.x + r.x, car.p.y + r.y };
        V2 d = rotv(0.0f, 1.0f);
        V2 W = { A.x + d.x * SUSP_MAX, A.y + d.y * SUSP_MAX };
        V2 n, t;
        terrain_frame(W.x, &n, &t);
        float gap = terrain_h(W.x) - W.y;
        float pen = WHEEL_R + gap * n.y; /* gap*|ny| com sinal de n.y<0 */
        w->contact = 0;
        w->comp = 0;
        if (pen > 0.0f) {
            float comp = pen;
            if (comp > SUSP_MAX + 14.0f) comp = SUSP_MAX + 14.0f;
            V2 vA = point_vel(r);
            float closing = -(vA.x * n.x + vA.y * n.y);
            float F = SUSP_K * comp + SUSP_C * closing;
            if (comp > SUSP_MAX) F += BUMP_K * (comp - SUSP_MAX);
            if (F < 0) F = 0;
            V2 Fv = { n.x * F, n.y * F };
            apply_force(r, Fv, dt);
            w->contact = 1;
            w->comp = comp > SUSP_MAX ? SUSP_MAX : comp;
            any_contact = 1;

            /* trao no ponto de contato */
            V2 P = { W.x - d.x * w->comp - n.x * WHEEL_R, W.y - d.y * w->comp - n.y * WHEEL_R };
            V2 rc = { P.x - car.p.x, P.y - car.p.y };
            V2 vc = point_vel(rc);
            float vt = vc.x * t.x + vc.y * t.y;
            float Ft = 0;
            if (gas) {
                float f = 1.0f - vt / MAX_SPEED;
                if (f < 0) f = 0;
                if (f > 1) f = 1;
                Ft = DRIVE_F * f;
            } else if (brake) {
                if (vt > 25.0f) Ft = -BRAKE_F;
                else if (vt > -REV_SPEED) Ft = -DRIVE_F * 0.5f;
            } else {
                Ft = -vt * 0.35f; /* resistencia de rolamento leve */
            }
            V2 Ftv = { t.x * Ft, t.y * Ft };
            V2 rce = { rc.x, rc.y * 0.1f }; /* reduz o efeito de empinar */
            apply_force(rce, Ftv, dt);
            w->spinw += (vt / WHEEL_R - w->spinw) * 0.25f;
        } else {
            if (gas) w->spinw += 140.0f * dt;
            else if (brake) w->spinw -= 140.0f * dt;
            else w->spinw *= (1.0f - 0.6f * dt);
            if (w->spinw > 50) w->spinw = 50;
            if (w->spinw < -50) w->spinw = -50;
        }
        w->spin += w->spinw * dt;
    }

    /* torque do motorista */
    float tq = any_contact ? TORQUE_GND : TORQUE_AIR;
    if (gas) car.w -= tq / CAR_INERTIA * dt;
    if (brake) car.w += tq / CAR_INERTIA * dt;
    if (!any_contact) car.w *= (1.0f - 0.25f * dt);

    collide_body();

    car.p.x += car.v.x * dt;
    car.p.y += car.v.y * dt;
    car.a += car.w * dt;

    float drag = 1.0f - 0.04f * dt;
    car.v.x *= drag;
    if (car.a > PI) car.a -= 2 * PI;
    if (car.a < -PI) car.a += 2 * PI;
}

/* -------------------------------------------------------------- jogo */
static void reset_run(void)
{
    memset(&car, 0, sizeof car);
    memset(coin_taken, 0, sizeof coin_taken);
    memset(fuel_taken, 0, sizeof fuel_taken);
    memset(coin_flash, 0, sizeof coin_flash);
    car.wh[0].lx = -40.0f; car.wh[0].ly = -2.0f;
    car.wh[1].lx = 34.0f;  car.wh[1].ly = -2.0f;
    car.p.x = 160.0f;
    car.p.y = terrain_h(160.0f) - 40.0f;
    car.fuel = FUEL_MAX;
    car.alive = 1;
    car.maxx = car.p.x;
    cam_x = car.p.x - 220.0f;
    cam_y = car.p.y - 230.0f;
}

void game_init(void)
{
    reset_run();
    g_state = ST_TITLE;
    g_time = 0;
}

static void collect(void)
{
    V2 pts[3];
    pts[0] = car.p;
    for (int i = 0; i < 2; i++) {
        V2 r = rotv(car.wh[i].lx, car.wh[i].ly + SUSP_MAX - car.wh[i].comp);
        pts[1 + i].x = car.p.x + r.x;
        pts[1 + i].y = car.p.y + r.y;
    }
    int i0 = (int)((car.p.x - 700.0f) / COIN_SPACING) - 3;
    for (int i = i0; i < i0 + 7; i++) {
        float x, y; int val;
        if (i < 0 || !coin_at(i, &x, &y, &val) || coin_taken[i]) continue;
        for (int k = 0; k < 3; k++) {
            float dx = pts[k].x - x, dy = pts[k].y - y;
            if (dx * dx + dy * dy < 34.0f * 34.0f) {
                coin_taken[i] = 1;
                coin_flash[i] = 0.35f;
                car.coins += val;
                break;
            }
        }
    }
    int j0 = (int)((car.p.x - 1700.0f) / 2500.0f);
    for (int j = j0 - 1; j <= j0 + 1; j++) {
        float x, y;
        if (j < 0 || !fuel_at(j, &x, &y) || fuel_taken[j]) continue;
        for (int k = 0; k < 3; k++) {
            float dx = pts[k].x - x, dy = pts[k].y - y;
            if (dx * dx + dy * dy < 40.0f * 40.0f) {
                fuel_taken[j] = 1;
                car.fuel = FUEL_MAX;
                break;
            }
        }
    }
}

void game_update(float dt, const Input *in)
{
    g_time += dt;
    if (g_state == ST_TITLE) {
        Input none = { 0, 0, 0 };
        physics_step(SUB_DT, &none);
        if (in->confirm) { reset_run(); g_state = ST_PLAY; }
    } else if (g_state == ST_OVER) {
        if (in->confirm) { reset_run(); g_state = ST_PLAY; }
    } else {
        if (dt > 0.05f) dt = 0.05f;
        int steps = (int)ceilf(dt / SUB_DT);
        for (int i = 0; i < steps; i++) physics_step(dt / (float)steps, in);

        if (car.alive) {
            car.fuel -= (2.0f + (in->gas ? 1.7f : 0.0f)) * dt;
            if (car.fuel <= 0.0f) {
                car.fuel = 0.0f;
                float sp = fabsf(car.v.x) + fabsf(car.v.y);
                car.stall_t = sp < 14.0f ? car.stall_t + dt : 0.0f;
                if (car.stall_t > 1.2f) { car.alive = 0; car.reason = "OUT OF FUEL"; }
            }
            collect();
            if (car.p.x > car.maxx) car.maxx = car.p.x;
        } else {
            car.dead_t += dt;
            if (car.dead_t > 1.4f) {
                int m = (int)game_distance_m();
                if (m > best_m) best_m = m;
                g_state = ST_OVER;
            }
        }
    }
    for (int i = 0; i < COIN_COUNT; i++) if (coin_flash[i] > 0) coin_flash[i] -= dt;

    /* camera */
    float tx = car.p.x - 230.0f + car.v.x * 0.12f;
    float ty = car.p.y - 225.0f;
    float k = 1.0f - expf(-5.0f * dt);
    cam_x += (tx - cam_x) * k;
    cam_y += (ty - cam_y) * (1.0f - expf(-3.0f * dt));
}

int   game_state(void) { return g_state; }
float game_distance_m(void) { float d = (car.maxx - 160.0f) / 32.0f; return d < 0 ? 0 : d; }
int   game_coins(void) { return car.coins; }
float game_fuel(void) { return car.fuel; }
float game_car_angle(void) { return car.a; }

/* ------------------------------------------------------------ render */
static uint32_t *FB;

static inline uint32_t blend(uint32_t dst, uint32_t src)
{
    uint32_t a = src >> 24;
    if (a == 0) return dst;
    if (a == 255) return src & 0xFFFFFF;
    uint32_t ia = 255 - a;
    uint32_t r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * ia) / 255;
    uint32_t g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * ia) / 255;
    uint32_t b = ((src & 255) * a + (dst & 255) * ia) / 255;
    return (r << 16) | (g << 8) | b;
}

static void fill_rect(int x, int y, int w, int h, uint32_t c)
{
    uint32_t a = c >> 24;
    if (a == 0) a = 255;
    for (int j = y < 0 ? 0 : y; j < y + h && j < SCR_H; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < SCR_W; i++)
            FB[j * SCR_W + i] = a == 255 ? (c & 0xFFFFFF) : blend(FB[j * SCR_W + i], (c & 0xFFFFFF) | (a << 24));
}

static void draw_img(const Img *im, float cx, float cy, float ang, float scale, int flip)
{
    float c = cosf(ang), s = sinf(ang);
    float hw = im->w * 0.5f * scale, hh = im->h * 0.5f * scale;
    float ext = fabsf(c) * hw + fabsf(s) * hh, exth = fabsf(s) * hw + fabsf(c) * hh;
    int x0 = (int)floorf(cx - ext), x1 = (int)ceilf(cx + ext);
    int y0 = (int)floorf(cy - exth), y1 = (int)ceilf(cy + exth);
    if (x1 < 0 || y1 < 0 || x0 >= SCR_W || y0 >= SCR_H) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    float inv = 1.0f / scale;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float u = (c * dx + s * dy) * inv + im->w * 0.5f;
            float v = (-s * dx + c * dy) * inv + im->h * 0.5f;
            int iu = (int)u, iv = (int)v;
            if (u < 0 || v < 0 || iu >= im->w || iv >= im->h) continue;
            if (flip) iu = im->w - 1 - iu;
            FB[y * SCR_W + x] = blend(FB[y * SCR_W + x], im->px[iv * im->w + iu]);
        }
    }
}

/* fonte 5x7 (maiusculas, digitos, pontuacao basica) */
static const struct { char c; const char *rows; } FONT[] = {
 {'A',"01110100011000111111100011000110001"},
 {'B',"11110100011000111110100011000111110"},
 {'C',"01110100011000010000100001000101110"},
 {'D',"11110100011000110001100011000111110"},
 {'E',"11111100001000011110100001000011111"},
 {'F',"11111100001000011110100001000010000"},
 {'G',"01110100011000010111100011000101111"},
 {'H',"10001100011000111111100011000110001"},
 {'I',"01110001000010000100001000010001110"},
 {'J',"00111000100001000010000101001001100"},
 {'K',"10001100101010011000101001001010001"},
 {'L',"10000100001000010000100001000011111"},
 {'M',"10001110111010110101100011000110001"},
 {'N',"10001110011010110011100011000110001"},
 {'O',"01110100011000110001100011000101110"},
 {'P',"11110100011000111110100001000010000"},
 {'Q',"01110100011000110001101011001001101"},
 {'R',"11110100011000111110101001001010001"},
 {'S',"01111100001000001110000010000111110"},
 {'T',"11111001000010000100001000010000100"},
 {'U',"10001100011000110001100011000101110"},
 {'V',"10001100011000110001100010101000100"},
 {'W',"10001100011000110101101011101110001"},
 {'X',"10001100010101000100010101000110001"},
 {'Y',"10001100010101000100001000010000100"},
 {'Z',"11111000010001000100010001000011111"},
 {'0',"01110100011001110101110011000101110"},
 {'1',"00100011000010000100001000010001110"},
 {'2',"01110100010000100010001000100011111"},
 {'3',"11110000010000101110000010000111110"},
 {'4',"00010001100101010010111110001000010"},
 {'5',"11111100001111000001000011000101110"},
 {'6',"00110010001000011110100011000101110"},
 {'7',"11111000010001000100010000100001000"},
 {'8',"01110100011000101110100011000101110"},
 {'9',"01110100011000101111000010001001100"},
 {':',"00000001000000000000001000000000000"},
 {'-',"00000000000000011111000000000000000"},
 {'.',"00000000000000000000000000110001100"},
 {'!',"00100001000010000100001000000000100"},
 {'/',"00001000010001000100010001000010000"},
 {'+',"00000001000010011111001000010000000"},
};

static const char *glyph(char c)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    for (unsigned i = 0; i < sizeof FONT / sizeof FONT[0]; i++)
        if (FONT[i].c == c) return FONT[i].rows;
    return NULL;
}

static int text_w(const char *s, int sc) { return (int)strlen(s) * 6 * sc - sc; }

static void draw_text(int x, int y, int sc, uint32_t col, const char *s)
{
    for (; *s; s++, x += 6 * sc) {
        const char *g = glyph(*s);
        if (!g) continue;
        for (int r = 0; r < 7; r++)
            for (int cc = 0; cc < 5; cc++)
                if (g[r * 5 + cc] == '1') fill_rect(x + cc * sc, y + r * sc, sc, sc, col);
    }
}

static void draw_text_shadow(int x, int y, int sc, uint32_t col, const char *s)
{
    draw_text(x + sc, y + sc, sc, 0x20202A, s);
    draw_text(x, y, sc, col, s);
}

static void draw_text_c(int cx, int y, int sc, uint32_t col, const char *s)
{
    draw_text_shadow(cx - text_w(s, sc) / 2, y, sc, col, s);
}

static void itoa_(int v, char *out)
{
    char tmp[16]; int n = 0;
    if (v <= 0) { out[0] = '0'; out[1] = 0; return; }
    while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}

static void draw_background(void)
{
    for (int y = 0; y < SCR_H; y++) {
        float t = (float)y / (float)(SCR_H - 1);
        uint32_t r = (uint32_t)(70 + 130 * t), g = (uint32_t)(160 + 72 * t), b = (uint32_t)(232 + 18 * t);
        uint32_t c = (r << 16) | (g << 8) | b;
        uint32_t *row = FB + y * SCR_W;
        for (int x = 0; x < SCR_W; x++) row[x] = c;
    }
    /* nuvens (parallax lento) */
    {
        const Img *cl = &img_clouds;
        float off = cam_x * 0.08f + g_time * 6.0f;
        int tw = cl->w;
        int base = -(int)fmodf(off, (float)tw);
        for (int k = -1; k < 3; k++) {
            int bx = base + k * tw;
            if (bx > SCR_W || bx + tw < 0) continue;
            for (int y = 0; y < cl->h; y++) {
                int sy = 18 + y;
                if (sy < 0 || sy >= SCR_H) continue;
                for (int x = 0; x < tw; x++) {
                    int sx = bx + x;
                    if (sx < 0 || sx >= SCR_W) continue;
                    FB[sy * SCR_W + sx] = blend(FB[sy * SCR_W + sx], cl->px[y * tw + x]);
                }
            }
        }
    }
    /* colinas distantes */
    for (int layer = 0; layer < 2; layer++) {
        float par = layer == 0 ? 0.18f : 0.34f;
        uint32_t col = layer == 0 ? 0xA8D070 : 0x8DC252;
        float base = layer == 0 ? 232.0f : 262.0f;
        float shift = (layer == 0 ? 120.0f : 0.0f) - cam_y * par * 0.5f;
        for (int x = 0; x < SCR_W; x++) {
            float wx = (cam_x * par + x) * (layer == 0 ? 0.008f : 0.012f);
            float h = base + shift + 24.0f * sinf(wx) + 12.0f * sinf(wx * 2.3f + 1.0f);
            for (int y = (int)h < 0 ? 0 : (int)h; y < SCR_H; y++) FB[y * SCR_W + x] = col;
        }
    }
}

static void draw_terrain(void)
{
    for (int sx = 0; sx < SCR_W; sx++) {
        float wx = cam_x + (float)sx;
        int gy = (int)(terrain_h(wx) - cam_y);
        int wxi = (int)floorf(wx);
        int start = gy < 0 ? 0 : gy;
        for (int y = start; y < SCR_H; y++) {
            int d = y - gy;
            uint32_t c;
            if (d < 2) c = 0x3F6B14;
            else if (d < 12) {
                c = img_grass.px[((d + (int)cam_y) & 31) * 32 + (wxi & 31)] & 0xFFFFFF;
            } else if (d < 15) c = 0x4A3320;
            else {
                int wy = y + (int)floorf(cam_y);
                c = img_dirt.px[(wy & 63) * 64 + (wxi & 63)] & 0xFFFFFF;
                uint32_t dk = (uint32_t)(d > 140 ? 140 : d);
                uint32_t sh = 255 - dk / 3;
                c = ((((c >> 16) & 255) * sh / 255) << 16) | ((((c >> 8) & 255) * sh / 255) << 8) | ((c & 255) * sh / 255);
            }
            FB[y * SCR_W + sx] = c;
        }
    }
}

static void draw_pickups(void)
{
    int i0 = (int)((cam_x - 700.0f) / COIN_SPACING) - 1;
    int i1 = (int)((cam_x + SCR_W - 700.0f) / COIN_SPACING) + 1;
    for (int i = i0; i <= i1; i++) {
        float x, y; int val;
        if (i < 0 || !coin_at(i, &x, &y, &val)) continue;
        if (coin_taken[i] && coin_flash[i] <= 0) continue;
        float bob = sinf(g_time * 5.0f + (float)i) * 2.5f;
        const Img *im = val == 5 ? &img_coin5 : val == 10 ? &img_coin10 : val == 25 ? &img_coin25 : &img_coin50;
        float sc = 1.0f, yy = y + bob - cam_y;
        if (coin_taken[i]) { float t = 1.0f - coin_flash[i] / 0.35f; sc = 1.0f + t * 0.7f; yy -= t * 24.0f; }
        draw_img(im, x - cam_x, yy, 0, sc, 0);
    }
    for (int j = 0; j < 128; j++) {
        float x, y;
        if (!fuel_at(j, &x, &y) || fuel_taken[j]) continue;
        if (x < cam_x - 40 || x > cam_x + SCR_W + 40) continue;
        draw_img(&img_fuel, x - cam_x, y + sinf(g_time * 3.0f + (float)j) * 3.0f - cam_y, 0, 1.2f, 0);
    }
}

static void draw_car(void)
{
    float cx = car.p.x - cam_x, cy = car.p.y - cam_y;
    /* rodas atras do chassi */
    for (int i = 0; i < 2; i++) {
        V2 r = rotv(car.wh[i].lx, car.wh[i].ly + SUSP_MAX - car.wh[i].comp);
        draw_img(&img_wheel, cx + r.x, cy + r.y, car.wh[i].spin, 1.0f, 0);
    }
    /* motorista */
    V2 b = rotv(-12.0f, -12.0f);
    draw_img(&img_body, cx + b.x, cy + b.y, car.a, 1.0f, 0);
    V2 h = rotv(HEAD_LX, HEAD_LY + 2.0f);
    float hang = car.alive ? car.a : car.a + 0.5f;
    draw_img(&img_head, cx + h.x, cy + h.y, hang, 1.0f, 0);
    V2 c = rotv(0.0f, 4.0f);
    draw_img(&img_car, cx + c.x, cy + c.y, car.a, 1.0f, 0);
}

static void draw_hud(void)
{
    char buf[32];
    /* combustivel */
    float f = car.fuel / FUEL_MAX;
    fill_rect(14, 14, 124, 18, 0x20202A);
    int fw = (int)(120.0f * f);
    uint32_t col = f > 0.5f ? 0x7BD62E : f > 0.25f ? 0xF2C230 : 0xE5472F;
    if (f <= 0.25f && ((int)(g_time * 4.0f) & 1)) col = 0xFFFFFF;
    fill_rect(16, 16, fw, 14, col);
    draw_text_shadow(144, 16, 2, 0xFFFFFF, "FUEL");
    /* moedas */
    draw_img(&img_coin25, 24, 56, 0, 1.0f, 0);
    itoa_(car.coins, buf);
    draw_text_shadow(44, 49, 2, 0xFFE24A, buf);
    /* distancia */
    itoa_((int)game_distance_m(), buf);
    strcat(buf, "M");
    draw_text_shadow(SCR_W - 16 - text_w(buf, 3), 14, 3, 0xFFFFFF, buf);
    itoa_(best_m, buf);
    char b2[40] = "BEST "; strcat(b2, buf); strcat(b2, "M");
    draw_text_shadow(SCR_W - 16 - text_w(b2, 1) , 40, 1, 0xFFFFFF, b2);
}

void game_render(uint32_t *fb)
{
    FB = fb;
    draw_background();
    draw_terrain();
    draw_pickups();
    draw_car();

    if (g_state == ST_TITLE) {
        fill_rect(0, 50, SCR_W, 96, 0x80000000u | 0x101828);
        draw_text_c(SCR_W / 2, 62, 4, 0xFFD23A, "HILL CLIMB");
        draw_text_c(SCR_W / 2, 98, 4, 0xFFD23A, "RACING 2");
        if ((int)(g_time * 2.0f) & 1) draw_text_c(SCR_W / 2, 176, 2, 0xFFFFFF, "PRESS X TO START");
        draw_text_c(SCR_W / 2, 300, 1, 0xFFFFFF, "R2 / RIGHT: GAS   L2 / LEFT: BRAKE   IN AIR: TILT");
        draw_text_c(SCR_W / 2, 316, 1, 0xDDDDDD, "FAN HOMEBREW - NOT AFFILIATED WITH FINGERSOFT");
    } else {
        draw_hud();
        if (g_state == ST_OVER) {
            fill_rect(0, 70, SCR_W, 170, 0x80000000u | 0x101828);
            draw_text_c(SCR_W / 2, 82, 4, 0xFF6A4A, car.reason ? car.reason : "GAME OVER");
            char buf[32], line[64];
            itoa_((int)game_distance_m(), buf);
            strcpy(line, "DISTANCE: "); strcat(line, buf); strcat(line, "M");
            draw_text_c(SCR_W / 2, 136, 2, 0xFFFFFF, line);
            itoa_(car.coins, buf);
            strcpy(line, "COINS: "); strcat(line, buf);
            draw_text_c(SCR_W / 2, 160, 2, 0xFFE24A, line);
            itoa_(best_m, buf);
            strcpy(line, "BEST: "); strcat(line, buf); strcat(line, "M");
            draw_text_c(SCR_W / 2, 184, 2, 0xFFFFFF, line);
            if ((int)(g_time * 2.0f) & 1) draw_text_c(SCR_W / 2, 214, 2, 0xFFFFFF, "PRESS X TO RETRY");
        }
    }
}

#ifdef DEBUG_DUMP
#include <stdio.h>
void game_debug(void)
{
    printf("p=(%.1f,%.1f) v=(%.1f,%.1f) a=%.2f w=%.2f c0=%d/%.1f c1=%d/%.1f\n", car.p.x, car.p.y, car.v.x, car.v.y,
           car.a, car.w, car.wh[0].contact, car.wh[0].comp, car.wh[1].contact, car.wh[1].comp);
}
#endif
