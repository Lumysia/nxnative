// Controller styles no host controller has (hle_hid.c includes it where its own statics are in scope)
// The styles no host controller is offered in: a GameCube controller, the NES (Lark), Super NES (Lucia) and Nintendo 64 (Lager) ones and Poke Ball Plus (Palma) read as not connected
enum { STYLE_NONE = 0, NPAD_GC_STATE = 0x30 };   // a GameCube state ends in its two trigger values
static int states_gc(void *out, int n, uint32_t id) {
    for (int i = 0; i < n; i++) { uint8_t *s = (uint8_t *)out + i * NPAD_GC_STATE; memset(s, 0, NPAD_GC_STATE); fill((NpadState *)s, id, STYLE_NONE); }
    return n > 0 ? n : 0;
}
HLE_FORCE("_ZN2nn3hid12GetNpadStateEPNS0_11NpadGcStateERKj", "GameCube controller current state (not connected on the host)", void, h_hid_StateGc, void *s, const uint32_t *id) { states_gc(s, 1, *id); }
HLE_FORCE("_ZN2nn3hid13GetNpadStatesEPNS0_11NpadGcStateEiRKj", "GameCube controller states (not connected on the host)", int, h_hid_StatesGc, void *s, int n, const uint32_t *id) { return states_gc(s, n, *id); }
HLE_FORCE("_ZN2nn3hid12GetNpadStateEPNS0_13NpadLarkStateERKj", "NES controller current state (not connected on the host)", void, h_hid_StateLark, NpadState *s, const uint32_t *id) { fill(s, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid13GetNpadStatesEPNS0_13NpadLarkStateEiRKj", "NES controller states (not connected on the host)", int, h_hid_StatesLark, NpadState *s, int n, const uint32_t *id) { return states(s, n, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid12GetNpadStateEPNS0_21NpadHandheldLarkStateERKj", "attached NES controllers current state (not connected on the host)", void, h_hid_StateHandheldLark, NpadState *s, const uint32_t *id) { fill(s, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid13GetNpadStatesEPNS0_21NpadHandheldLarkStateEiRKj", "attached NES controllers states (not connected on the host)", int, h_hid_StatesHandheldLark, NpadState *s, int n, const uint32_t *id) { return states(s, n, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid12GetNpadStateEPNS0_14NpadLuciaStateERKj", "Super NES controller current state (not connected on the host)", void, h_hid_StateLucia, NpadState *s, const uint32_t *id) { fill(s, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid13GetNpadStatesEPNS0_14NpadLuciaStateEiRKj", "Super NES controller states (not connected on the host)", int, h_hid_StatesLucia, NpadState *s, int n, const uint32_t *id) { return states(s, n, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid12GetNpadStateEPNS0_14NpadLagerStateERKj", "Nintendo 64 controller current state (not connected on the host)", void, h_hid_StateLager, NpadState *s, const uint32_t *id) { fill(s, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid13GetNpadStatesEPNS0_14NpadLagerStateEiRKj", "Nintendo 64 controller states (not connected on the host)", int, h_hid_StatesLager, NpadState *s, int n, const uint32_t *id) { return states(s, n, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid12GetNpadStateEPNS0_14NpadPalmaStateERKj", "Poke Ball Plus current state (not connected on the host)", void, h_hid_StatePalma, NpadState *s, const uint32_t *id) { fill(s, *id, STYLE_NONE); }
HLE_FORCE("_ZN2nn3hid13GetNpadStatesEPNS0_14NpadPalmaStateEiRKj", "Poke Ball Plus states (not connected on the host)", int, h_hid_StatesPalma, NpadState *s, int n, const uint32_t *id) { return states(s, n, *id, STYLE_NONE); }
