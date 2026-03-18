#include "lwip/tcp.h"
#include "main.h"
#include "e727_spi.h"
#include <string.h>
#include <stdio.h>

#define TCP_SPI_PORT 7

extern SPI_HandleTypeDef  hspi4;
extern UART_HandleTypeDef huart3;   // UART for debug output

// optional: small helper to send a string over UART
static void uart_print(const char *s)
{
    HAL_UART_Transmit(&huart3, (uint8_t *)s, strlen(s), HAL_MAX_DELAY);
}

static err_t tcp_spi_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    // connection closed by remote side
    if ((p == NULL) || (err != ERR_OK)) {
        if (p != NULL) {
            pbuf_free(p);
        }
        tcp_close(tpcb);
        return ERR_OK;
    }

    // tell TCP we've taken the data
    tcp_recved(tpcb, p->tot_len);

    // === CONCAT TCP PAYLOAD TO ONE COMMAND STRING ===
    char cmd_buf[128];
    uint16_t cmd_len = 0;

    struct pbuf *q;
    for (q = p; q != NULL; q = q->next) {
        if (cmd_len + q->len < sizeof(cmd_buf) - 1) {
            memcpy(&cmd_buf[cmd_len], q->payload, q->len);
            cmd_len += q->len;
        } else {
            // truncate if too long
            uint16_t copy_len = (sizeof(cmd_buf) - 1) - cmd_len;
            memcpy(&cmd_buf[cmd_len], q->payload, copy_len);
            cmd_len += copy_len;
            break;
        }
    }
    cmd_buf[cmd_len] = 0; // null-terminate ASCII command

    // === PRINT TCP RX ON UART ===
    uart_print("\r\nTCP RX: ");
    HAL_UART_Transmit(&huart3, (uint8_t *)cmd_buf, cmd_len, HAL_MAX_DELAY);
    uart_print("\r\n");

    // === SEND GCS COMMAND VIA SPI ===
    uint8_t  e727_response[128];
    uint16_t resp_len = e727_send_gcs_command_verbose(cmd_buf, e727_response);

    // === PRINT RESPONSE ON UART (HEX + ASCII) ===
    uart_print("SPI Response (HEX): ");
    for (uint16_t i = 0; i < resp_len; i++) {
        char hex[4];
        sprintf(hex, "%02X ", e727_response[i]);
        HAL_UART_Transmit(&huart3, (uint8_t *)hex, strlen(hex), HAL_MAX_DELAY);
    }
    uart_print("\r\nSPI Response (ASCII): ");
    HAL_UART_Transmit(&huart3, e727_response, resp_len, HAL_MAX_DELAY);
    uart_print("\r\n");

    // === SEND RESPONSE BACK OVER TCP ===
    if (resp_len > 0) {
        err_t wr_err = tcp_write(tpcb, e727_response, resp_len, TCP_WRITE_FLAG_COPY);
        if (wr_err == ERR_OK) {
            tcp_output(tpcb);
        }
    }

    // free incoming data
    pbuf_free(p);
    return ERR_OK;
}

static err_t tcp_spi_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    LWIP_UNUSED_ARG(arg);
    LWIP_UNUSED_ARG(err);

    // register receive callback for this connection
    tcp_recv(newpcb, tcp_spi_recv);

    uart_print("TCP-SPI client connected\r\n");
    return ERR_OK;
}

void tcp_spi_bridge_init(void)
{
    struct tcp_pcb *pcb = tcp_new();
    if (pcb == NULL) {
        uart_print("tcp_new failed\r\n");
        return;
    }

    err_t err = tcp_bind(pcb, IP_ADDR_ANY, TCP_SPI_PORT);
    if (err != ERR_OK) {
        uart_print("tcp_bind failed\r\n");
        tcp_close(pcb);
        return;
    }

    pcb = tcp_listen(pcb);
    tcp_accept(pcb, tcp_spi_accept);

    uart_print("TCP-SPI Bridge initialized on port 7\r\n");
}
