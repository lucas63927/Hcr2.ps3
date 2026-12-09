#ifndef GAME_H
#define GAME_H
#include <stdint.h>

#define SCR_W 640
#define SCR_H 360

typedef struct {
    int gas;      /* acelerar / inclinar nariz p/ cima no ar */
    int brake;    /* frear / re / inclinar nariz p/ baixo no ar */
    int confirm;  /* 1 apenas no frame em que o botao foi pressionado */
} Input;

void game_init(void);
void game_update(float dt, const Input *in);
void game_render(uint32_t *fb); /* fb: SCR_W*SCR_H pixels, 0x00RRGGBB */

/* para testes */
int   game_state(void);
float game_distance_m(void);
int   game_coins(void);
float game_fuel(void);
float game_car_angle(void);

#endif
