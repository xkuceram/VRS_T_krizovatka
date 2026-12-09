#include "serial_port.h"

#if (SERIAL_PORT_RX_SIZE & (SERIAL_PORT_RX_SIZE - 1U)) != 0U || (SERIAL_PORT_TX_SIZE & (SERIAL_PORT_TX_SIZE - 1U)) != 0U
#error "Velkosti bufferov musia byt mocniny 2"
#endif

#define RX_MARK_LOST  0x100U                /* znacka straty dat (mimo rozsahu bajtu 0x00 - 0xFF) */

static UART_HandleTypeDef *port_uart = NULL;

/* ---------------------------------------------------------------------------
 * Prijem: prerusenie zapisuje rx_head, hlavna slucka zapisuje rx_tail.
 * Polozky su 16-bitove, aby sa popri bajtoch dala ulozit aj znacka straty.
 * Bajty mozu obsadit najviac RX_SIZE - 1 poloziek, posledne miesto je
 * vyhradene pre znacku straty, aby sa vzdy dala vlozit.
 * ------------------------------------------------------------------------- */
static uint16_t rx_buf[SERIAL_PORT_RX_SIZE];
static volatile uint32_t rx_head = 0;      /* sem zapise dalsiu polozku prerusenie */
static volatile uint32_t rx_tail = 0;      /* odtialto cita hlavna slucka */
static volatile bool rx_discard = false;   /* zahadzuje sa zvysok poskodeneho riadka */
static volatile bool rx_error_seen = false;/* chybny bajt uz spracoval RxCpltCallback */
static volatile uint32_t rx_lost_count = 0;
static uint8_t rx_byte;                    /* sem HAL prijme jeden bajt */

/* ---------------------------------------------------------------------------
 * Odosielanie: hlavna slucka zapisuje tx_head, prerusenie posuva tx_tail
 * ------------------------------------------------------------------------- */
static uint8_t tx_buf[SERIAL_PORT_TX_SIZE];
static volatile uint32_t tx_head = 0;      /* sem zapisuje hlavna slucka */
static volatile uint32_t tx_tail = 0;      /* odtialto sa odosiela */
static volatile uint16_t tx_chunk = 0;     /* dlzka prave odosielaneho useku */
static volatile bool tx_busy = false;

static void rx_start(void)
{
    (void)HAL_UART_Receive_IT(port_uart, &rx_byte, 1U);
}

static bool is_line_end(uint8_t b)
{
    return b == (uint8_t)'\r' || b == (uint8_t)'\n';
}

/*
 * Vola sa z prerusenia: bajt b sa stratil (plny buffer) alebo prisiel s chybou.
 * Rozpracovany riadok sa zneplatni znackou. Ak bol strateny bajt koniec riadka,
 * riadok tym skoncil a dalsi prijem pokracuje hned normalne. Inak sa zvysok
 * riadka zahodi az po najblizsi koniec riadka. Pocas zahadzovania sa druha
 * znacka nevklada (jeden poskodeny riadok = jedna odpoved).
 */
static void rx_lost_byte(uint8_t b, bool value_known)
{
    rx_lost_count = rx_lost_count + 1U;
    if (!rx_discard && (rx_head - rx_tail) < SERIAL_PORT_RX_SIZE)
    {
        rx_buf[rx_head & (SERIAL_PORT_RX_SIZE - 1U)] = (uint16_t)RX_MARK_LOST;
        rx_head = rx_head + 1U;
    }
    rx_discard = !(value_known && is_line_end(b));
}

/* Vola sa z prerusenia pre kazdy prijaty bajt */
static void rx_store(uint8_t b)
{
    if (rx_discard)
    {
        if (is_line_end(b))
        {
            rx_discard = false;                     /* hranica riadka: dalej sa prijima normalne */
        }
        return;
    }
    if ((rx_head - rx_tail) < (SERIAL_PORT_RX_SIZE - 1U))
    {
        rx_buf[rx_head & (SERIAL_PORT_RX_SIZE - 1U)] = b;
        rx_head = rx_head + 1U;
    }
    else
    {
        rx_lost_byte(b, true);                      /* plny buffer, bajt sa stratil */
    }
}

/* Spusti odoslanie suvisleho useku od tx_tail. Vola sa so zakazanymi preruseniami
 * alebo z obsluhy prerusenia. */
static void tx_start_next(void)
{
    const uint32_t used = tx_head - tx_tail;
    if (used == 0U)
    {
        tx_busy = false;
        return;
    }

    const uint32_t start = tx_tail & (SERIAL_PORT_TX_SIZE - 1U);
    uint32_t len = SERIAL_PORT_TX_SIZE - start;     /* po koniec pola */
    if (len > used)
    {
        len = used;
    }

    tx_chunk = (uint16_t)len;
    tx_busy = true;
    if (HAL_UART_Transmit_IT(port_uart, &tx_buf[start], (uint16_t)len) != HAL_OK)
    {
        tx_busy = false;                            /* skusi sa znova pri dalsom zapise */
    }
}

void SerialPort_Init(UART_HandleTypeDef *huart)
{
    port_uart = huart;
    rx_head = rx_tail = 0;
    tx_head = tx_tail = 0;
    tx_busy = false;
    rx_discard = false;
    rx_error_seen = false;
    rx_lost_count = 0;
    rx_start();
}

SerialPortRx SerialPort_Read(char *c)
{
    if (rx_tail == rx_head)
    {
        return SERIAL_PORT_RX_EMPTY;
    }
    const uint16_t item = rx_buf[rx_tail & (SERIAL_PORT_RX_SIZE - 1U)];
    rx_tail = rx_tail + 1U;
    if (item == (uint16_t)RX_MARK_LOST)
    {
        return SERIAL_PORT_RX_LOST;
    }
    *c = (char)item;
    return SERIAL_PORT_RX_CHAR;
}

size_t SerialPort_TxFree(void)
{
    return (size_t)(SERIAL_PORT_TX_SIZE - (tx_head - tx_tail));
}

bool SerialPort_Write(const char *data, size_t len)
{
    if (port_uart == NULL || len > SerialPort_TxFree())
    {
        return false;                               /* nezmesti sa cele - nezapise sa nic */
    }
    for (size_t i = 0; i < len; i++)
    {
        tx_buf[(tx_head + i) & (SERIAL_PORT_TX_SIZE - 1U)] = (uint8_t)data[i];
    }
    tx_head = tx_head + (uint32_t)len;              /* data su v buffri az po skopirovani */

    /* kratko zakazeme prerusenia, aby sa odosielanie nespustilo dvakrat
     * (hlavna slucka aj TxCpltCallback by naraz videli tx_busy == false) */
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (!tx_busy)
    {
        tx_start_next();
    }
    if (primask == 0U)
    {
        __enable_irq();
    }
    return true;
}

uint32_t SerialPort_RxLostCount(void)
{
    return rx_lost_count;
}

/* ---------------------------------------------------------------------------
 * Callbacky HAL - volaju sa z obsluhy prerusenia USART2_IRQHandler.
 * Musia byt kratke: iba presunu bajt a spustia dalsi prenos.
 * ------------------------------------------------------------------------- */

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart != port_uart)
    {
        return;
    }
    /* HAL pri chybe (PE, FE, NE, ORE) nastavi ErrorCode este pred tymto callbackom
     * a az po nom zavola HAL_UART_ErrorCallback. Bajt s chybou sa preto nesmie
     * zaradit ako platny znak - inak by sa napr. poskodeny koncovy LF vykonal.
     * ErrorCode treba precitat skor, nez ho rx_start (HAL_UART_Receive_IT) vynuluje. */
    if (huart->ErrorCode != HAL_UART_ERROR_NONE)
    {
        rx_lost_byte(rx_byte, true);
        rx_error_seen = true;                       /* ErrorCallback uz stratu nezapocita znova */
    }
    else
    {
        rx_store(rx_byte);
    }
    rx_start();                                     /* hned cakame na dalsi bajt */
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart != port_uart)
    {
        return;
    }
    tx_tail = tx_tail + tx_chunk;                   /* usek je odoslany */
    tx_start_next();                                /* pripadne zvysok (po pretoceni buffera) */
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart != port_uart)
    {
        return;
    }
    /* Pri chybe (napr. pretecenie ORE, chyba ramca FE) sa bajt stratil alebo je
     * poskodeny. Ak ho uz spracoval RxCpltCallback, riadok je zneplatneny.
     * Inak (chyba bez prijateho bajtu) sa zneplatni teraz - hodnota straty nie je
     * znama, preto sa zvysok riadka zahodi. Prijem sa vzdy znova spusti,
     * inak by zariadenie prestalo prijimat prikazy. */
    if (rx_error_seen)
    {
        rx_error_seen = false;
    }
    else
    {
        rx_lost_byte(0U, false);
    }
    rx_start();
}
