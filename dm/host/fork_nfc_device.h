// nn::nfc's device calls (hle_sdk16.c includes it where its own statics are in scope)
// nn::nfc's device calls act on the same device and the same scanned amiibo as nn::nfp's: device handle, TagInfo, the states up to tag removed and the result module (115) are shared.
// The SDK's own go through the session nfc::Initialize would have opened. Only an amiibo dump can be on the reader, so MIFARE Classic blocks and raw commands find no tag
HLE_FORCE("_ZN2nn3nfc11ListDevicesEPNS0_12DeviceHandleEPii", "NFC device list: nfp's device", Result, h_nfc_List, NfpDeviceHandle *out, int *n, int max) { return h_nfp_List(out, n, max); }
HLE_FORCE("_ZN2nn3nfc14GetDeviceStateERKNS0_12DeviceHandleE", "NFC device state: nfp's", int, h_nfc_DevState, const NfpDeviceHandle *h) { return h_nfp_State(h); }
HLE_FORCE("_ZN2nn3nfc9GetNpadIdEPjRKNS0_12DeviceHandleE", "controller the NFC device is on", Result, h_nfc_NpadId, uint32_t *out, const NfpDeviceHandle *h) { return h_nfp_NpadId(out, h); }
HLE_FORCE("_ZN2nn3nfc14StartDetectionERKNS0_12DeviceHandleE", "start tag detection: finds the scanned amiibo", Result, h_nfc_Start, const NfpDeviceHandle *h) { return h_nfp_Start(h); }
HLE_FORCE("_ZN2nn3nfc14StartDetectionERKNS0_12DeviceHandleENS0_11NfcProtocolE", "start tag detection for a protocol: finds the scanned amiibo when it is NFC-A", Result, h_nfc_StartProto, const NfpDeviceHandle *h, uint32_t protocol) {
    if (protocol & 1) return h_nfp_Start(h);
    pthread_mutex_lock(&g_nfp_mu); g_nfp_state = NFP_STATE_SEARCH; pthread_mutex_unlock(&g_nfp_mu); return RES_OK;
}
HLE_FORCE("_ZN2nn3nfc13StopDetectionERKNS0_12DeviceHandleE", "stop tag detection", Result, h_nfc_Stop, const NfpDeviceHandle *h) { return h_nfp_Stop(h); }
HLE_FORCE("_ZN2nn3nfc10GetTagInfoEPNS0_7TagInfoERKNS0_12DeviceHandleE", "tag info: the scanned amiibo's", Result, h_nfc_TagInfo, uint8_t *out, const NfpDeviceHandle *h) { return h_nfp_TagInfo(out, h); }
HLE_FORCE("_ZN2nn3nfc19AttachActivateEventEPNS_2os15SystemEventTypeERKNS0_12DeviceHandleE", "tag placed event", Result, h_nfc_AttachAct, void *ev, const NfpDeviceHandle *h) { return h_nfp_AttachAct(ev, h); }
HLE_FORCE("_ZN2nn3nfc21AttachDeactivateEventEPNS_2os15SystemEventTypeERKNS0_12DeviceHandleE", "tag removed event", Result, h_nfc_AttachDeact, void *ev, const NfpDeviceHandle *h) { return h_nfp_AttachDeact(ev, h); }
HLE_FORCE("_ZN2nn3nfc29AttachAvailabilityChangeEventEPNS_2os15SystemEventTypeE", "NFC availability change event; never signalled", void, h_nfc_AttachAvail, void *ev) { hle_bind_system_event(ev, 0); }
HLE_FORCE("_ZN2nn3nfc14IsErrorVisibleEv", "whether the system shows NFC errors", unsigned, h_nfc_ErrVisible, void) { return h_nfp_ErrVisible(); }
HLE_FORCE("_ZN2nn3nfc15SetErrorVisibleEb", "whether the system shows NFC errors; the host shows none", void, h_nfc_SetErrVisible, unsigned on) { h_nfp_SetErrVisible(on); }
HLE_FORCE("_ZN2nn3nfc10ReadMifareEPNS0_19MifareReadBlockDataERKNS0_12DeviceHandleEPKNS0_24MifareReadBlockParameterEm", "read MIFARE Classic blocks: no such tag", Result, h_nfc_ReadMifare, void *out, const NfpDeviceHandle *h, const void *blocks, size_t n) {
    (void)out; (void)h; (void)blocks; (void)n; return NFP_RES_TAG_NOT_FOUND;
}
HLE_FORCE("_ZN2nn3nfc11WriteMifareERKNS0_12DeviceHandleEPKNS0_25MifareWriteBlockParameterEm", "write MIFARE Classic blocks: no such tag", Result, h_nfc_WriteMifare, const NfpDeviceHandle *h, const void *blocks, size_t n) {
    (void)h; (void)blocks; (void)n; return NFP_RES_TAG_NOT_FOUND;
}
HLE_FORCE("_ZN2nn3nfc24SendCommandByPassThroughEPvPmRKNS0_12DeviceHandleEPKvmmNS_8TimeSpanE", "raw command to the tag: no tag that takes one", Result, h_nfc_PassThrough,
          void *out, size_t *got, const NfpDeviceHandle *h, const void *command, size_t n, size_t max, int64_t timeout) {
    (void)out; (void)h; (void)command; (void)n; (void)max; (void)timeout; if (got) *got = 0; return NFP_RES_TAG_NOT_FOUND;
}
HLE_FORCE("_ZN2nn3nfc22KeepPassThroughSessionERKNS0_12DeviceHandleE", "keep a raw command session: no tag that takes one", Result, h_nfc_KeepPass, const NfpDeviceHandle *h) { (void)h; return NFP_RES_TAG_NOT_FOUND; }
HLE_FORCE("_ZN2nn3nfc25ReleasePassThroughSessionERKNS0_12DeviceHandleE", "end a raw command session: none is open", Result, h_nfc_ReleasePass, const NfpDeviceHandle *h) { (void)h; return NFP_RES_TAG_NOT_FOUND; }
