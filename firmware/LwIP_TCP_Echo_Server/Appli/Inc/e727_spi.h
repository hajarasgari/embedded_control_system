/* e727_spi.h - E-727 SPI Interface for STM32
 * Follows PI E-727 User Manual SPI protocol exactly
 * Single-frame 22-byte transfers, 8-bit SPI mode 0
 */

#ifndef E727_SPI_H
#define E727_SPI_H

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Public Types
 * ------------------------------------------------------------------------- */
typedef int e727_status_t;  // 0=no data, 1=more chars, 2=complete response

/* -------------------------------------------------------------------------
 * Constants (E-727 Manual) - ALL DEFINED HERE
 * ------------------------------------------------------------------------- */
#define E727_FRAME_BYTES   22u    // 11 words = 22 bytes
#define E727_DS2_OFFSET    2u     // bytes 2-3 (GCS chars)
#define E727_DS1_OFFSET    4u     // bytes 4-19 (positions)
#define E727_CRC_LEN       20u    // CRC16 over bytes 0-19
#define E727_PIDST_FIXED   0x10u  // PIDST header
#define E727_CNT1_4AXES    0x04u  // 4 axes
#define E727_GCS_MAX       64u    // Max GCS command length
#define E727_TIMEOUT_MS    50u    // GCS response timeout

/* -------------------------------------------------------------------------
 * Public Functions
 * ------------------------------------------------------------------------- */

/* Send single 22-byte frame, fills global RX buffer
 * SPI4 must be 8-bit, Mode 0, NSS=Software (CS GPIO) */
void e727_send_frame(void);
void e727_send_frame_wordwise(void);
//void e727_send_frame_wordwise(void);

/* Send GCS command over SPI, returns length of response
 * Example: e727_send_gcs_command("*IDN?\n") */


/* Verbose version writes response to user buffer */
uint16_t e727_send_gcs_command_verbose(const char* cmd, uint8_t* response);

// Wordwise variants (CS per 16-bit, debug/manual-strict p.157 Fig39)
uint16_t e727_send_gcs_command_wordwise_verbose(const char* cmd, uint8_t* response);
uint16_t e727_send_gcs_command_wordwise(const char* cmd);

/* Stream 4-axis positions (DataCtrl=00, DS1=floats) */
void e727_set_positions(float pos1, float pos2, float pos3, float pos4);

// Wordwise position set (debug, CS per word)
void e727_set_positions_wordwise(float pos1, float pos2, float pos3, float pos4);

/* DEBUG: Print RX frame header over UART */
void e727_debug_dump_rx(void);

#ifdef __cplusplus
}
#endif

#endif /* E727_SPI_H */
