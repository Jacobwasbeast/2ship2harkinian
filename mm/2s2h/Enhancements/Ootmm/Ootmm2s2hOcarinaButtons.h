#ifndef OOTMM_2S2H_OCARINA_BUTTONS_H
#define OOTMM_2S2H_OCARINA_BUTTONS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Grant an MM ocarina button from an OoTMM item id (MM_BUTTON_A/_C_UP/_C_DOWN/_C_LEFT/_C_RIGHT).
void Ootmm_GrantOcarinaButtonMm(const char* itemId);
// Clear note buttons the player doesn't own (only when MM button shuffle is active); returns the filtered bitfield.
uint32_t Ootmm_FilterOcarinaButtonsMm(uint32_t buttons);
#ifdef __cplusplus
}
#endif
#endif
