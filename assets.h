#ifndef ASSETS_H
#define ASSETS_H
#include <stdint.h>
typedef struct { int w, h; const uint32_t *px; } Img;
extern const Img img_car;
extern const Img img_wheel;
extern const Img img_head;
extern const Img img_body;
extern const Img img_coin5;
extern const Img img_coin10;
extern const Img img_coin25;
extern const Img img_coin50;
extern const Img img_fuel;
extern const Img img_dirt;
extern const Img img_grass;
extern const Img img_clouds;
#endif
