// crisp.h: a sheet's small pictures made twice as big in the background, their edges kept (a PC's big screen)
#pragma once
#include <stdbool.h>
#include <stdint.h>

// one picture, w x h, of a sheet this many bytes a row: twice as big into out (its own bytes a row)
void crisp_one(const uint8_t * px, int row, int w, int h, uint8_t * out, int out_row);
