/* Compact binary PC-link v2 command handlers (explicit PC Mode only). */
#ifndef OPENLCR_C_PC_LINK_H
#define OPENLCR_C_PC_LINK_H

#include <stdint.h>

#define PC_STATUS_OK                  0x00U
#define PC_STATUS_BAD_PAYLOAD         0x01U
#define PC_STATUS_UNSUPPORTED_CMD     0x02U
#define PC_STATUS_BAD_ARG             0x03U
#define PC_STATUS_BAD_STATE           0x04U
#define PC_STATUS_NO_DATA             0x06U
#define PC_STATUS_VERSION_UNSUPPORTED 0x07U

#define PC_FUNCTION_NONE      0U
#define PC_FUNCTION_COMPONENT 1U
#define PC_FUNCTION_ZENER     2U
#define PC_FUNCTION_CONTINUITY 3U
#define PC_FUNCTION_LIVE_R    4U
#define PC_FUNCTION_POT       5U
#define PC_FUNCTION_DHT       6U
#define PC_FUNCTION_IR        7U
#define PC_FUNCTION_ONEWIRE   8U

/* Application hooks implemented by the main loop.  PC Mode is part of the
 * single firmware image, so pc_link calls these directly instead of carrying
 * a callback table. */
uint8_t pc_link_app_function_start(uint8_t function);
uint8_t pc_link_app_function_stop(void);
uint8_t pc_link_app_get_function(void);

void pc_link_begin(void);
/* Process pending RX bytes; returns 1 after SESSION_END was acknowledged. */
uint8_t pc_link_service(void);
void pc_link_end(void);

/* Serialize the acquired g_measure state as the latched compact result,
 * incrementing result_seq.  Called by the application after a completed
 * COMPONENT/ZENER acquisition. */
void pc_link_latch_result(void);

#endif /* OPENLCR_C_PC_LINK_H */
