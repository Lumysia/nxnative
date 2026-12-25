// nvdrv (the NVIDIA driver service): the host takes over NVN entirely and has no use for it; only the SDK movie library's hardware decoder (subsdk0's NVOMX → NvRmChannelOpen) opens /dev/nvhost-* directly.
// The original NvOsDrvOpen first connects to the nvdrv service; the host has no service process and the SDK aborts on the spot (Engage aborted when Unity created a decoder at startup).
// Takeover: opening a device always fails (fd = -1), and ioctls / mappings / event queries all return an error, so the decoder takes its own failure path
#include "sf_table.h"

#define NV_ERR 3   // NvError: non-zero means failure (3 = not initialized)

HLE_FORCE("NvOsDrvOpen", "nvdrv open device: the host has no nvdrv, returns −1", int, h_nvos_Open, const char *path) {
    static int red; if (!red++) LOG("[RED] nvdrv: cannot open %s (the host has no nvdrv; only hardware movie decoding uses it)", path ? path : "(null)");
    return -1;
}
HLE_FORCE("NvOsDrvClose", "nvdrv close device; nothing to do", void, h_nvos_Close, int fd) { (void)fd; }
HLE_FORCE("NvOsDrvIoctl", "nvdrv ioctl: returns an error", int, h_nvos_Ioctl, int fd, uint32_t req, void *arg, size_t n) { (void)fd; (void)req; (void)arg; (void)n; return NV_ERR; }
HLE_FORCE("NvOsDrvIoctl2", "nvdrv ioctl2: returns an error", int, h_nvos_Ioctl2, int fd, uint32_t req, void *arg, size_t n) { (void)fd; (void)req; (void)arg; (void)n; return NV_ERR; }
HLE_FORCE("NvOsDrvIoctl3", "nvdrv ioctl3: returns an error", int, h_nvos_Ioctl3, int fd, uint32_t req, void *arg, size_t n) { (void)fd; (void)req; (void)arg; (void)n; return NV_ERR; }
HLE_FORCE("NvOsDrvMapSharedMem", "nvdrv shared memory map: returns an error", int, h_nvos_MapShared, int fd) { (void)fd; return NV_ERR; }
HLE_FORCE("_Z17NvOsDrvQueryEventijPN2nn2os15SystemEventTypeE", "nvdrv query event: returns an error", int, h_nvos_QueryEvent, int fd, uint32_t id, void *ev) { (void)fd; (void)id; (void)ev; return NV_ERR; }

// nvdrv by name ([NV services](https://switchbrew.org/wiki/NV_services)): the service is there and every device fails to open, so a client of its own takes the same path as the SDK's above
static Result nv_open(sf_req *r) {
    char path[64] = {0};
    sf_span from = sf_in(r, 0);
    memcpy(path, from.p, from.size < sizeof path ? from.size : sizeof path - 1);
    return put(r, (uint32_t[]){(uint32_t)h_nvos_Open(path), NV_ERR}, 8);
}
static Result nv_failed(sf_req *r) { return put_u32(r, NV_ERR); }
static Result nv_status(sf_req *r) { return put(r, (uint32_t[9]){[8] = NV_ERR}, 36); }   // 0x20 bytes of status, then the error
SF_IFACE(nv_driver, "nvdrv", CALL(0, nv_open), CALL(1, nv_failed), OK(2), OK(3), CALL(4, nv_failed), CALL(5, nv_failed), CALL(6, nv_status), OKS(7, 10), CALL(11, nv_failed), CALL(12, nv_failed), OK(13));
SF_TABLE_SERVICE("nvdrv", nv_driver);
