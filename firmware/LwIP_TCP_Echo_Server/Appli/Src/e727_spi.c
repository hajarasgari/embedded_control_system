/* ============================================================================
   E-727 SPI Interface Driver for STM32
   ============================================================================
   Implements PI E-727 manual (E727T0005, p.142-160) FastIF protocol:
   - 22-byte packets (PIDST+CTR2CNT1+DS2(2B)+DS1(16B pos)+CRC16)
   - LDAT low per packet (fall: latch E-727 pos, rise: load host targets)
   - CS low per 16-bit word (11 pulses/packet) or full packet (high-speed)
   - GCS via DS2 fragments (1-2 ASCII bytes/packet)
   - MSB-first bytes, 8-bit SPI, >15MHz SCLK

   Key Manual References:
   - Packet: p.144, LDAT/CS: p.157, Timing: p.160, GCS: p.154-155

   Usage:
   1. Init SPI4 (8-bit, MSB, CPOL=0/CPHA=1? verify scope)
   2. e727_init() → Query axes/config
   3. e727_set_positions() → Servo streaming
   4. e727_send_gcs_command("SVO?\n") → Query

   Hardware: LVDS DisplayPort 20-pin, STM32 SPI4 → LVDS Tx (e.g. DS90LV001)
   ============================================================================ */

#include "main.h"
#include "e727_spi.h"
#include <string.h>
#include <stdio.h>

extern SPI_HandleTypeDef hspi4;

// Defines (match manual p.144: 1+1+2+16+2=22B)
#define E727_FRAME_BYTES 22
#define E727_PIDST_FIXED 0x10     // p.144 PIDST=0x10 (ACK=0,RToggle=0 init)
#define E727_DS2_OFFSET  2        // Bytes 2-3: GCS/flags
#define E727_DS1_OFFSET  4        // Bytes 4-19: 4×float pos (MSB first)
#define E727_CRC_OFFSET  20       // Bytes 20-21: CRC16
#define E727_CRC_LEN     20       // CRC over first 20B
#define E727_CNT1_4AXES  0x03     // CNT1=3 (4 axes max, adjust via "NAX?")
#define E727_GCS_MAX     256      // Max GCS response buffer
#define E727_TIMEOUT_MS  5000     // GCS timeout (ms)
#define E727_INTERPKT_US 1000     // LDAT high min (1ms safe >220ns TLDH p.160)

// Globals
static uint8_t e727_tx_frame[E727_FRAME_BYTES];
static uint8_t e727_rx_frame[E727_FRAME_BYTES];
static uint8_t e727_stoggle_tx = 0;     // Host toggle (flip each packet)
static uint8_t e727_rtoggle_last = 0;   // E-727 toggle (last valid)
static uint8_t e727_num_axes = 4;       // From "NAX?" (default 4)

/* ============================================================================
   CRC16 (p.144): x^16+x^15+x^2+1 (0x8005), init 0xFFFF, no reflect/invert
   ============================================================================ */
static uint16_t e727_crc16(const uint8_t* data, uint16_t len)
{
    uint16_t crc = 0xFFFF;
    for (uint16_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t j = 0; j < 8; j++) {
            if (crc & 0x8000) crc = (crc << 1) ^ 0x8005;
            else              crc <<= 1;
        }
    }
    return crc;
}

/* ============================================================================
   Build CTR2CNT1 byte (p.145): bit7=SToggle,6=TwoBytes,5-4=DataCtrl,3-0=CNT1
   DataCtrl: 0x00=pos only, 0x01=init, 0x02=1B GCS, 0x03=2B GCS/end
   ============================================================================ */
static uint8_t e727_build_ctr2(uint8_t stoggle, uint8_t twobytes, uint8_t datactrl)
{
    return (stoggle   ? 0x80 : 0) |
           (twobytes  ? 0x40 : 0) |
           (datactrl  << 4)  |
           e727_num_axes;
}

/* ============================================================================
   Zero DS1 (keep last positions, p.145 "repeat last target values")
   ============================================================================ */
static void e727_ds1_keep_positions(void)
{
    memset(&e727_tx_frame[E727_DS1_OFFSET], 0, 16);  // 0=repeat last
}

/* ============================================================================
   Append CRC16 to tx frame
   ============================================================================ */
static void e727_add_crc(void)
{
    uint16_t crc = e727_crc16(e727_tx_frame, E727_CRC_LEN);
    e727_tx_frame[20] = (crc >> 8);
    e727_tx_frame[21] = (crc & 0xFF);
}

/* ============================================================================
   Parse rx: ACK(bit0),RToggle(bit1),CRCerr(bit2),DataCtrl(5-4),TwoBytes(6)
   Returns: 0=invalid, 1=1B GCS, 2=2B/end fragment (p.151 receiver chart)
   ============================================================================ */
static int e727_parse_response(void)
{
    // CRC check FIRST (manual: CRCerr bit2 set if fail)
    uint16_t rx_crc = (e727_rx_frame[20] << 8) | e727_rx_frame[21];
    if (e727_crc16(e727_rx_frame, E727_CRC_LEN) != rx_crc) {
        return 0;  // CRC fail
    }

    uint8_t pidst = e727_rx_frame[0];
    uint8_t ctr2cnt1 = e727_rx_frame[1];
    uint8_t ctr2 = ctr2cnt1 >> 4;
    uint8_t datactrl = ctr2 & 0x03;
    uint8_t twobytes = (ctr2 >> 2) & 0x01;
    uint8_t ack = pidst & 0x01;
    uint8_t rtoggle = (pidst >> 1) & 0x01;
    uint8_t crcerr = (pidst >> 2) & 0x01;

    if (!ack || crcerr || (rtoggle == e727_rtoggle_last)) {
        return 0;  // No ACK, CRCerr, or toggle repeat
    }
    e727_rtoggle_last = rtoggle;

    // Valid GCS fragment?
    if (datactrl == 0x02 || datactrl == 0x03) {
        return (datactrl == 0x03) ? 2 : 1;  // 2B/end or 1B
    }
    return 0;
}

/* ============================================================================
   Send single 22B packet (high-speed preferred, p.156 Fig40)
   LDAT low full → CS low full → 176 SCLK → CS/LDAT high
   Flip SToggle each call for continuous streaming
   ============================================================================ */
void e727_send_frame(void)
{
    HAL_GPIO_WritePin(E727_LDAT_GPIO_PORT, E727_LDAT_GPIO_PIN, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(E727_CS_GPIO_PORT, E727_CS_GPIO_PIN, GPIO_PIN_RESET);
    HAL_SPI_TransmitReceive(&hspi4, e727_tx_frame, e727_rx_frame, E727_FRAME_BYTES, HAL_MAX_DELAY);
    HAL_GPIO_WritePin(E727_CS_GPIO_PORT, E727_CS_GPIO_PIN, GPIO_PIN_SET);
    HAL_GPIO_WritePin(E727_LDAT_GPIO_PORT, E727_LDAT_GPIO_PIN, GPIO_PIN_SET);
}

/* ============================================================================
   Wordwise: CS per 16-bit (debug/manual-strict, p.157 Fig39)
   ============================================================================ */
void e727_send_frame_wordwise(void)  // Internal/debug only
{
    uint8_t tx2[2], rx2[2];

    HAL_GPIO_WritePin(E727_LDAT_GPIO_PORT, E727_LDAT_GPIO_PIN, GPIO_PIN_RESET);
    for (int i = 0; i < E727_FRAME_BYTES; i += 2) {
        tx2[0] = e727_tx_frame[i];
        tx2[1] = e727_tx_frame[i + 1];
        HAL_GPIO_WritePin(E727_CS_GPIO_PORT, E727_CS_GPIO_PIN, GPIO_PIN_RESET);
        HAL_SPI_TransmitReceive(&hspi4, tx2, rx2, 2, HAL_MAX_DELAY);
        HAL_GPIO_WritePin(E727_CS_GPIO_PORT, E727_CS_GPIO_PIN, GPIO_PIN_SET);
        e727_rx_frame[i] = rx2[0];
        e727_rx_frame[i + 1] = rx2[1];
    }
    HAL_GPIO_WritePin(E727_LDAT_GPIO_PORT, E727_LDAT_GPIO_PIN, GPIO_PIN_SET);
}

/* ============================================================================
   Public: Send GCS cmd via DS2 fragments (p.154 "GCS Command Transfer")
   Phase1: Init packet (DataCtrl=0x01)
   Phase2: Send fragments (0x02/0x03, 1-2B each)
   Phase3: Poll response until DataCtrl=0x03
   Returns bytes copied to response (null-term)
   ============================================================================ */
uint16_t e727_send_gcs_command_verbose(const char* cmd, uint8_t* response)
{
    uint16_t cmd_len = strlen((char*)cmd);
    if (cmd_len > E727_GCS_MAX) cmd_len = E727_GCS_MAX;

    char cmd_buf[E727_GCS_MAX + 1];
    memcpy(cmd_buf, cmd, cmd_len);
    if (cmd_buf[cmd_len - 1] != '\n') cmd_buf[cmd_len++] = '\n';  // GCS requires \n

    uint16_t cmd_pos = 0, resp_pos = 0;
    uint32_t timeout = HAL_GetTick() + E727_TIMEOUT_MS;

    // Phase 1: Init (DataCtrl=0x01, clear pipeline p.151)
    e727_stoggle_tx = 0;
    memset(e727_tx_frame, 0, E727_FRAME_BYTES);
    e727_tx_frame[0] = E727_PIDST_FIXED;
    e727_tx_frame[1] = e727_build_ctr2(e727_stoggle_tx, 0, 0x01);
    e727_ds1_keep_positions();
    e727_add_crc();
    e727_send_frame();
    HAL_Delay(E727_INTERPKT_US / 1000);

    // Phase 2: Send fragments
    while (cmd_pos < cmd_len && HAL_GetTick() < timeout) {
        uint8_t bytes_left = cmd_len - cmd_pos;
        uint8_t twobytes = (bytes_left >= 2);
        uint8_t datactrl = (bytes_left <= 2) ? 0x03 : 0x02;

        e727_stoggle_tx ^= 1;
        memset(e727_tx_frame, 0, E727_FRAME_BYTES);
        e727_tx_frame[0] = E727_PIDST_FIXED;
        e727_tx_frame[1] = e727_build_ctr2(e727_stoggle_tx, twobytes, datactrl);

        e727_tx_frame[E727_DS2_OFFSET + 0] = cmd_buf[cmd_pos++];
        if (twobytes) {
            e727_tx_frame[E727_DS2_OFFSET + 1] = cmd_buf[cmd_pos++];
        } else {
            e727_tx_frame[E727_DS2_OFFSET + 1] = 0;
        }

        e727_ds1_keep_positions();
        e727_add_crc();
        e727_send_frame();
        HAL_Delay(E727_INTERPKT_US / 1000);
    }

    // Phase 3: Poll response
//    while (HAL_GetTick() < timeout) {
//
//        e727_stoggle_tx ^= 1;   // toggle every packet
//
//        memset(e727_tx_frame, 0, E727_FRAME_BYTES);
//        e727_tx_frame[0] = E727_PIDST_FIXED;
//        e727_tx_frame[1] = e727_build_ctr2(e727_stoggle_tx, 0, 0x00);  // Pos-only poll
//        e727_ds1_keep_positions();
//        e727_add_crc();
//        e727_send_frame();
//        HAL_Delay(E727_INTERPKT_US / 1000);
//
//        int status = e727_parse_response();
//        if (status > 0) {
//            if (resp_pos < E727_GCS_MAX - 1) {
//                response[resp_pos++] = e727_rx_frame[E727_DS2_OFFSET + 0];
//                if (status == 2 && resp_pos < E727_GCS_MAX - 1) {
//                    response[resp_pos++] = e727_rx_frame[E727_DS2_OFFSET + 1];
//                }
//            }
//            if (status == 2) break;  // End fragment
//        }
//    }

    response[resp_pos] = 0;
    return resp_pos;
}

/* ============================================================================
   Simplified GCS (static buffer)
   ============================================================================ */
uint16_t e727_send_gcs_command(const char* cmd)
{
    static uint8_t resp[E727_GCS_MAX + 1];
    return e727_send_gcs_command_verbose(cmd, resp);
}

/* ============================================================================
   E-727 SPI Wordwise GCS (Debug/Strict Manual Compliance)
   Uses CS per 16-bit word (11 pulses/packet, Fig39 p.159)
   Identical logic to single-frame, just send_frame_wordwise()
   ============================================================================ */
uint16_t e727_send_gcs_command_wordwise_verbose(const char* cmd, uint8_t* response)
{
    uint16_t cmd_len = strlen((char*)cmd);
    if (cmd_len > E727_GCS_MAX) cmd_len = E727_GCS_MAX;

    char cmd_buf[E727_GCS_MAX + 1];
    memcpy(cmd_buf, cmd, cmd_len);
    if (cmd_buf[cmd_len - 1] != '\n') cmd_buf[cmd_len++] = '\n';

    uint16_t cmd_pos = 0, resp_pos = 0;
    uint32_t timeout = HAL_GetTick() + E727_TIMEOUT_MS;

    // Phase 1: Init
    e727_stoggle_tx = 0;
    memset(e727_tx_frame, 0, E727_FRAME_BYTES);
    e727_tx_frame[0] = E727_PIDST_FIXED;
    e727_tx_frame[1] = e727_build_ctr2(e727_stoggle_tx, 0, 0x01);
    e727_ds1_keep_positions();
    e727_add_crc();
    e727_send_frame_wordwise();  // WORDWISE
    HAL_Delay(E727_INTERPKT_US / 1000);

    // Phase 2: Send fragments
    while (cmd_pos < cmd_len && HAL_GetTick() < timeout) {
        uint8_t bytes_left = cmd_len - cmd_pos;
        uint8_t twobytes = (bytes_left >= 2);
        uint8_t datactrl = (bytes_left <= 2) ? 0x03 : 0x02;

        e727_stoggle_tx ^= 1;
        memset(e727_tx_frame, 0, E727_FRAME_BYTES);
        e727_tx_frame[0] = E727_PIDST_FIXED;
        e727_tx_frame[1] = e727_build_ctr2(e727_stoggle_tx, twobytes, datactrl);

        e727_tx_frame[E727_DS2_OFFSET + 0] = cmd_buf[cmd_pos++];
        if (twobytes) {
            e727_tx_frame[E727_DS2_OFFSET + 1] = cmd_buf[cmd_pos++];
        } else {
            e727_tx_frame[E727_DS2_OFFSET + 1] = 0;
        }

        e727_ds1_keep_positions();
        e727_add_crc();
        e727_send_frame_wordwise();  // WORDWISE
        HAL_Delay(E727_INTERPKT_US / 1000);
    }

    // Phase 3: Poll response
//    while (HAL_GetTick() < timeout) {
//        memset(e727_tx_frame, 0, E727_FRAME_BYTES);
//        e727_tx_frame[0] = E727_PIDST_FIXED;
//        e727_tx_frame[1] = e727_build_ctr2(0, 0, 0x00);
//        e727_ds1_keep_positions();
//        e727_add_crc();
//        e727_send_frame_wordwise();  // WORDWISE
//        HAL_Delay(E727_INTERPKT_US / 1000);
//
//        int status = e727_parse_response();
//        if (status > 0) {
//            if (resp_pos < E727_GCS_MAX - 1) {
//                response[resp_pos++] = e727_rx_frame[E727_DS2_OFFSET + 0];
//                if (status == 2 && resp_pos < E727_GCS_MAX - 1) {
//                    response[resp_pos++] = e727_rx_frame[E727_DS2_OFFSET + 1];
//                }
//            }
//            if (status == 2) break;
//        }
//    }

    response[resp_pos] = 0;
    return resp_pos;
}

/* ============================================================================
   Simplified wordwise GCS (static buffer)
   ============================================================================ */
uint16_t e727_send_gcs_command_wordwise(const char* cmd)
{
    static uint8_t resp[E727_GCS_MAX + 1];
    return e727_send_gcs_command_wordwise_verbose(cmd, resp);
}


/* ============================================================================
   Set 4-axis targets (DS1 float32, big-endian MSB p.145)
   Call repeatedly for streaming (toggle auto-flips)
   ============================================================================ */
void e727_set_positions(float pos1, float pos2, float pos3, float pos4)
{
    float pos[4] = {pos1, pos2, pos3, pos4};
    memset(e727_tx_frame, 0, E727_FRAME_BYTES);
    e727_tx_frame[0] = E727_PIDST_FIXED;
    // Toggle auto-flipped in send_frame()

    for (int i = 0; i < e727_num_axes; i++) {  // Support <4 axes
        uint8_t* b = (uint8_t*)&pos[i];
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 0] = b[3];  // MSB
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 1] = b[2];
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 2] = b[1];
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 3] = b[0];  // LSB
    }
    e727_add_crc();
    e727_send_frame();
}

/* ============================================================================
   Set positions WORDWISE (CS per 16-bit word, debug only)
   Identical to e727_set_positions() but uses wordwise transport
   ============================================================================ */
void e727_set_positions_wordwise(float pos1, float pos2, float pos3, float pos4)
{
    float pos[4] = {pos1, pos2, pos3, pos4};
    memset(e727_tx_frame, 0, E727_FRAME_BYTES);
    e727_tx_frame[0] = E727_PIDST_FIXED;
    // Toggle auto-flipped in send_frame_wordwise()

    for (int i = 0; i < e727_num_axes; i++) {
        uint8_t* b = (uint8_t*)&pos[i];
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 0] = b[3];  // MSB first p.145
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 1] = b[2];
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 2] = b[1];
        e727_tx_frame[E727_DS1_OFFSET + 4*i + 3] = b[0];  // LSB
    }
    e727_add_crc();
    e727_send_frame_wordwise();  // WORDWISE transport
}

/* ============================================================================
   Init: Query num axes, FastIF config (call once)
   ============================================================================ */
void e727_init(void)
{
    // Query axes: "NAX?" → set e727_num_axes
    uint16_t axes = e727_send_gcs_command("NAX?\n");
    if (axes > 0) {
        // Parse response[0]-'0' etc. (simplified)
        e727_num_axes = 4;  // Default, parse properly
    }

    // Enable FastIF targets: "FAI? 1 1 1 1" (axis usage=1 target)
    e727_send_gcs_command("FAI 1 1 1 1\n");  // Volatile, save WPA 100 lvl1

    printf("E727 Init: %d axes\n", e727_num_axes);
}

/* ============================================================================
   Debug: Dump last rx frame
   ============================================================================ */
void e727_debug_dump_rx(void)
{
    printf("RX: %02X %02X | DS2:%02X%02X | CRC:%02X%02X\n",
           e727_rx_frame[0], e727_rx_frame[1],
           e727_rx_frame[2], e727_rx_frame[3],
           e727_rx_frame[20], e727_rx_frame[21]);
}
