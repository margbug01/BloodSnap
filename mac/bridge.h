#ifndef MYSS_MAC_BRIDGE_H
#define MYSS_MAC_BRIDGE_H

#include <stdint.h>
#include <stddef.h>

// Version and runtime environment probe
uint32_t myss_mac_abi_version(void);
double myss_mac_main_screen_scale(void);
int32_t myss_mac_has_screen_capture_permission(void);

#endif
