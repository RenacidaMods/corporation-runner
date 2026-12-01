// The AdLib sound chip: a Yamaha YM3812 (OPL2) emulated by ymfm (Aaron Giles, BSD licence,
// src/third_party/ymfm). C calls in, so the rest of the runner stays C.
#include <stdint.h>

#include "ymfm_opl.h"

namespace {
ymfm::ymfm_interface intf;
ymfm::ym3812 chip(intf);
}

extern "C" {

// The AdLib card's 3.58 MHz clock: 49,716 samples a second
#define OPL_CLOCK 3579545u

uint32_t opl_rate(void) { return chip.sample_rate(OPL_CLOCK); }

void opl_reset(void) { chip.reset(); }

void opl_write(int reg, int value) {
  chip.write(0, (uint8_t)reg);
  chip.write(1, (uint8_t)value);
}

// n mono samples at opl_rate()
void opl_generate(int16_t *out, int n) {
  ymfm::ym3812::output_data o;
  for (int i = 0; i < n; i++) {
    chip.generate(&o, 1);
    int32_t v = o.data[0];
    out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
}

}
