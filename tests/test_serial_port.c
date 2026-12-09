/*
 * Testy hardverovej vrstvy USART (serial_port) a obsluhy terminalu (serial_service)
 * na PC: strata dat pri prijme, chyba UART uprostred prikazu, plny TX buffer
 * a nasledna obnova komunikacie.
 *
 * HAL je nahradeny suborom tests/stubs/stm32f3xx_hal.h. Test sa sprava ako
 * USART2: prijaty bajt zapise do buffera, ktory pripravil HAL_UART_Receive_IT,
 * a zavola HAL_UART_RxCpltCallback. Odosielanie sa dokonci az vtedy, ked test
 * zavola tx_complete() - tak sa da nasimulovat pomala linka a plny TX buffer.
 *
 *   gcc -std=c99 -Wall -Wextra -Istubs -I../Core/Inc test_serial_port.c ../Core/Src/serial_port.c \
 *       ../Core/Src/serial_service.c ../Core/Src/traffic_serial.c -o test_serial_port
 *   ./test_serial_port
 * alebo v priecinku tests: make
 */

#include <stdio.h>
#include <string.h>
#include "stm32f3xx_hal.h"
#include "serial_port.h"
#include "serial_service.h"
#include "traffic_serial.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* --------------------------------------------------------------------------
 * Nahrada USART2 (HAL)
 * ------------------------------------------------------------------------ */

static UART_HandleTypeDef huart2;
static uint8_t *rx_target = NULL;          /* kam HAL prijme dalsi bajt */
static int rx_armed = 0;
static const uint8_t *tx_data = NULL;      /* prave odosielany usek */
static uint16_t tx_len = 0;
static char wire[4096];                    /* co uz odislo do terminalu */
static size_t wire_len = 0;

HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *huart, uint8_t *data, uint16_t size)
{
    if (rx_armed || size != 1U)
    {
        return HAL_BUSY;
    }
    huart->ErrorCode = HAL_UART_ERROR_NONE;        /* ako UART_Start_Receive_IT v HAL */
    rx_target = data;
    rx_armed = 1;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *huart, const uint8_t *data, uint16_t size)
{
    (void)huart;
    if (tx_data != NULL)
    {
        return HAL_BUSY;
    }
    tx_data = data;
    tx_len = size;
    return HAL_OK;
}

/* prijme jeden bajt ako USART2 (prerusenie RXNE) */
static void uart_rx_byte(char b)
{
    CHECK(rx_armed, "prijem nie je spusteny - bajt 0x%02X by sa stratil", (unsigned)(uint8_t)b);
    if (!rx_armed)
    {
        return;
    }
    rx_armed = 0;
    *rx_target = (uint8_t)b;
    HAL_UART_RxCpltCallback(&huart2);
}

static void uart_rx(const char *s)
{
    for (; *s != '\0'; s++)
    {
        uart_rx_byte(*s);
    }
}

/*
 * Bajt prijaty s chybou - presne poradie z HAL_UART_IRQHandler:
 * HAL nastavi ErrorCode, potom RxISR zavola RxCpltCallback a az potom ErrorCallback.
 * blocking = 1: chyba ORE, HAL po RxCpltCallback ukonci prijem (UART_EndRxTransfer).
 */
static void uart_rx_error_byte(char b, uint32_t error, int blocking)
{
    CHECK(rx_armed, "prijem nie je spusteny");
    huart2.ErrorCode = error;
    rx_armed = 0;
    *rx_target = (uint8_t)b;
    HAL_UART_RxCpltCallback(&huart2);
    if (blocking)
    {
        rx_armed = 0;
    }
    HAL_UART_ErrorCallback(&huart2);
    huart2.ErrorCode = HAL_UART_ERROR_NONE;
}

/* chyba UART bez prijateho bajtu: HAL ukonci prijem a zavola iba ErrorCallback */
static void uart_error(void)
{
    rx_armed = 0;
    HAL_UART_ErrorCallback(&huart2);
}

/* dokonci prave odosielany usek; vrati 1, ak nejaky bol */
static int tx_complete(void)
{
    if (tx_data == NULL)
    {
        return 0;
    }
    memcpy(wire + wire_len, tx_data, tx_len);
    wire_len += tx_len;
    wire[wire_len] = '\0';
    tx_data = NULL;
    tx_len = 0;
    HAL_UART_TxCpltCallback(&huart2);
    return 1;
}

/* hlavna slucka + linka, kym je co robit */
static void run_until_idle(void)
{
    do
    {
        SerialService_Poll();
    } while (tx_complete());
}

/* --------------------------------------------------------------------------
 * Nahrada automatu
 * ------------------------------------------------------------------------ */

static int calls_mode = 0, calls_signal = 0;
static SerialTarget last_target;

static SerialResult fake_mode(SerialMode mode)
{
    (void)mode;
    calls_mode++;
    return SERIAL_RESULT_OK;
}

static SerialResult fake_signal(SerialTarget target, SerialColor color)
{
    (void)color;
    calls_signal++;
    last_target = target;
    return SERIAL_RESULT_OK;
}

static void fake_status(SerialStatus *st)
{
    memset(st, 0, sizeof *st);
    st->mode = SERIAL_MODE_CONTROL;
    st->next = SERIAL_MODE_NONE;
    st->ready = 1;
}

static const TrafficSerialHandlers fake_handlers = {fake_mode, fake_signal, fake_status};

static const char *const STATUS_REPLY =
    "OK MODE=CONTROL NEXT=- READY=1 A=RED A_S=OFF B_R=RED B_D=RED C=RED C_S=OFF P=RED CAR_C=0 P_REQ=0\r\n";

static void start(void)
{
    rx_armed = 0;
    tx_data = NULL;
    tx_len = 0;
    wire_len = 0;
    wire[0] = '\0';
    calls_mode = calls_signal = 0;
    TrafficSerial_Init(&fake_handlers);
    SerialPort_Init(&huart2);
}

static void print_escaped(const char *s)
{
    for (; *s != '\0'; s++)
    {
        if (*s == '\r')      printf("\\r");
        else if (*s == '\n') printf("\\n");
        else                 putchar(*s);
    }
}

static void expect_wire(const char *expected)
{
    printf("  terminal: ");
    print_escaped(wire_len ? wire : "(nic)");
    printf("\n");
    CHECK(strcmp(wire, expected) == 0, "ocakavane \"%s\"", expected);
}

/* pocet vyskytov podretazca */
static int count_of(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = strstr(hay, needle); p != NULL; p = strstr(p + 1, needle))
    {
        n++;
    }
    return n;
}

/* --------------------------------------------------------------------------
 * Testy
 * ------------------------------------------------------------------------ */

static void test_normal(void)
{
    printf("\nBezna komunikacia cez prerusenia\n");
    start();
    uart_rx("STATUS\r\n");
    run_until_idle();
    uart_rx("SET A_S GREEN\n");
    run_until_idle();
    char expected[256];
    snprintf(expected, sizeof expected, "%sOK\r\n", STATUS_REPLY);
    expect_wire(expected);
    CHECK(calls_signal == 1 && last_target == SERIAL_TARGET_A_S, "SET A_S GREEN sa neodovzdal automatu");
    CHECK(rx_armed, "po spracovani ma prijem stale bezat");
}

static void test_rx_overflow(void)
{
    printf("\nPlny RX buffer - strata znakov uprostred prikazu\n");
    start();

    /* Hlavna slucka nebezi (nic sa nevybera). 6 x "MODE DEMO\n" = 60 B + "SET A" = 65 B,
     * do RX buffera sa zmesti 63 bajtov. Strata nastane v "SET A_S GREEN" - bez
     * ochrany by z neho mohlo vzniknut ine, platne "SET A GREEN". */
    for (int i = 0; i < 6; i++)
    {
        uart_rx("MODE DEMO\n");
    }
    uart_rx("SET A_S GREEN\n");
    CHECK(SerialPort_RxLostCount() > 0U, "strata sa nezaznamenala");

    run_until_idle();
    expect_wire("OK\r\nOK\r\nOK\r\nOK\r\nOK\r\nOK\r\nERR SYNTAX\r\n");
    CHECK(calls_mode == 6, "6 celych prikazov MODE sa malo vykonat, vykonalo sa %d", calls_mode);
    CHECK(calls_signal == 0, "poskodeny SET sa nesmie odovzdat automatu");

    printf("  obnova: dalsi prikaz sa spracuje normalne\n");
    wire_len = 0; wire[0] = '\0';
    uart_rx("SET B GREEN\r\n");
    run_until_idle();
    expect_wire("OK\r\n");
    CHECK(calls_signal == 1 && last_target == SERIAL_TARGET_B, "po obnove sa SET B GREEN nevykonal spravne");
}

static void test_uart_error(void)
{
    printf("\nChyba UART uprostred prikazu\n");
    start();

    /* cast prikazu uz je v buffri a dokonca spracovana, potom chyba (napr. FE) */
    uart_rx("SET A");
    run_until_idle();
    uart_error();
    CHECK(rx_armed, "po chybe UART sa prijem nespustil znova");
    uart_rx("_S GREEN\r\n");                        /* zvysok poskodeneho riadka sa zahodi */
    run_until_idle();
    expect_wire("ERR SYNTAX\r\n");
    CHECK(calls_signal == 0, "poskodeny prikaz sa nesmie odovzdat automatu");

    printf("  chyba skor, nez hlavna slucka stihla nieco precitat\n");
    wire_len = 0; wire[0] = '\0';
    uart_rx("MODE CON");
    uart_error();
    uart_rx("TROL\n");
    run_until_idle();
    expect_wire("ERR SYNTAX\r\n");
    CHECK(calls_mode == 0, "poskodeny MODE sa nesmie odovzdat automatu");

    printf("  obnova: dalsi prikaz sa spracuje normalne\n");
    wire_len = 0; wire[0] = '\0';
    uart_rx("STATUS\n");
    run_until_idle();
    expect_wire(STATUS_REPLY);
}

static void test_error_byte_order(void)
{
    char expected[256];

    printf("\nChybny bajt: HAL vola RxCpltCallback skor ako ErrorCallback\n");

    printf("  chyba ramca (FE) na koncovom LF - prikaz sa nesmie vykonat\n");
    start();
    uart_rx("SET A GREEN");
    uart_rx_error_byte('\n', HAL_UART_ERROR_FE, 0);
    run_until_idle();
    expect_wire("ERR SYNTAX\r\n");
    CHECK(calls_signal == 0, "poskodeny SET sa nesmie odovzdat automatu");
    CHECK(rx_armed, "prijem ma bezat dalej");
    printf("  prvy STATUS po chybe dostane odpoved\n");
    wire_len = 0; wire[0] = '\0';
    uart_rx("STATUS\n");
    run_until_idle();
    expect_wire(STATUS_REPLY);

    printf("  pretecenie (ORE, blokujuca chyba) na koncovom LF\n");
    start();
    uart_rx("SET A GREEN");
    uart_rx_error_byte('\n', HAL_UART_ERROR_ORE, 1);
    CHECK(rx_armed, "po blokujucej chybe sa prijem nespustil znova");
    uart_rx("STATUS\n");
    run_until_idle();
    snprintf(expected, sizeof expected, "ERR SYNTAX\r\n%s", STATUS_REPLY);
    expect_wire(expected);
    CHECK(calls_signal == 0, "poskodeny SET sa nesmie odovzdat automatu");

    printf("  chyba na CR z CRLF - nasledujuci LF ani dalsi prikaz sa nezahodia\n");
    start();
    uart_rx("SET A GREEN");
    uart_rx_error_byte('\r', HAL_UART_ERROR_NE, 0);
    uart_rx("\n");
    uart_rx("STATUS\r\n");
    run_until_idle();
    expect_wire(expected);
    CHECK(calls_signal == 0, "poskodeny SET sa nesmie odovzdat automatu");

    printf("  chyba na znaku uprostred - zvysok riadka sa zahodi\n");
    start();
    uart_rx("SET A");
    uart_rx_error_byte('_', HAL_UART_ERROR_FE, 0);
    uart_rx("S GREEN\n");
    uart_rx("STATUS\n");
    run_until_idle();
    expect_wire(expected);
    CHECK(calls_signal == 0, "poskodeny SET sa nesmie odovzdat automatu");
    CHECK(SerialPort_RxLostCount() == 1U, "jedna chyba sa ma zapocitat raz, nie %u-krat",
          (unsigned)SerialPort_RxLostCount());
}

static void test_overflow_on_line_end(void)
{
    char expected[512];

    printf("\nPretecenie RX presne na konci riadka\n");

    printf("  strateny LF - prvy STATUS po strate dostane odpoved\n");
    start();
    for (int i = 0; i < 5; i++)
    {
        uart_rx("MODE DEMO\n");                     /* 5 x 10 B = 50 B */
    }
    uart_rx("SET A_S GREEN");                       /* + 13 B = 63 B, RX buffer je plny */
    uart_rx("\n");                                  /* tento LF sa stratil */
    run_until_idle();
    uart_rx("STATUS\n");
    run_until_idle();
    snprintf(expected, sizeof expected, "OK\r\nOK\r\nOK\r\nOK\r\nOK\r\nERR SYNTAX\r\n%s", STATUS_REPLY);
    expect_wire(expected);
    CHECK(calls_mode == 5 && calls_signal == 0, "vykonane MODE %d (ocakavane 5), SET %d (ocakavane 0)",
          calls_mode, calls_signal);

    printf("  strateny CR aj LF z CRLF - prvy STATUS po strate dostane odpoved\n");
    start();
    for (int i = 0; i < 3; i++)
    {
        uart_rx("MODE DEMO\r\n");                   /* 3 x 11 B = 33 B */
    }
    uart_rx("MODE DEMO\n");                         /* + 10 B */
    uart_rx("STATUS\n");                            /* + 7 B = 50 B */
    uart_rx("SET A_S GREEN");                       /* + 13 B = 63 B */
    uart_rx("\r\n");                                /* CR aj LF sa stratili */
    run_until_idle();
    uart_rx("STATUS\r\n");
    run_until_idle();
    snprintf(expected, sizeof expected, "OK\r\nOK\r\nOK\r\nOK\r\n%sERR SYNTAX\r\n%s", STATUS_REPLY, STATUS_REPLY);
    expect_wire(expected);
    CHECK(calls_mode == 4 && calls_signal == 0, "vykonane MODE %d (ocakavane 4), SET %d (ocakavane 0)",
          calls_mode, calls_signal);
}

static void test_tx_full(void)
{
    printf("\nPlny TX buffer - pomala linka\n");
    start();

    /* Linka nic neodosiela (tx_complete sa nevola). Kazda odpoved STATUS ma ~100 B,
     * do TX buffera (256 B) sa zmestia dve. Dalsie prikazy musia pockat v RX buffri. */
    uart_rx("STATUS\n");
    uart_rx("STATUS\n");
    uart_rx("STATUS\n");
    uart_rx("STATUS\n");
    for (int i = 0; i < 5; i++)
    {
        SerialService_Poll();
    }
    CHECK(SerialPort_TxFree() < TRAFFIC_SERIAL_REPLY_MAX, "TX buffer mal byt takmer plny");

    printf("  linka sa uvolni - vsetky odpovede musia prist cele\n");
    run_until_idle();
    CHECK(count_of(wire, STATUS_REPLY) == 4, "prisli %d cele odpovede STATUS z 4", count_of(wire, STATUS_REPLY));
    CHECK(count_of(wire, "\r\n") == 4, "pocet riadkov %d, ocakavane 4 (bez skratenych odpovedi)", count_of(wire, "\r\n"));

    printf("  priamy zapis: SerialPort_Write zapise vsetko alebo nic\n");
    start();
    char big[200];
    memset(big, 'x', sizeof big);
    CHECK(SerialPort_Write(big, sizeof big), "200 B sa malo zmestit do prazdneho buffera");
    CHECK(!SerialPort_Write(big, 100), "100 B sa nema zmestit, ked je volnych 56 B");
    CHECK(SerialPort_TxFree() == SERIAL_PORT_TX_SIZE - 200U, "neuspesny zapis nesmie nic zapisat");
    run_until_idle();
    CHECK(wire_len == 200U, "odislo %u B, ocakavanych 200", (unsigned)wire_len);
}

static void test_tx_full_and_rx_overflow(void)
{
    printf("\nPlny TX aj RX buffer naraz a nasledna obnova\n");
    start();

    /* Linka stoji, terminal posiela dalej. Po dvoch odpovediach sa TX zaplni,
     * prikazy sa hromadia v RX buffri, az kym sa aj ten neprepni. */
    for (int i = 0; i < 12; i++)
    {
        uart_rx("STATUS\n");                        /* 12 x 7 B = 84 B */
        SerialService_Poll();
    }
    CHECK(SerialPort_RxLostCount() > 0U, "RX buffer mal pretiect");

    run_until_idle();
    const int full = count_of(wire, STATUS_REPLY);
    const int errors = count_of(wire, "ERR SYNTAX\r\n");
    printf("  %d celych odpovedi STATUS, %d x ERR SYNTAX, ziadna skratena\n", full, errors);
    CHECK(errors == 1, "strata v RX ma dat prave jednu ERR SYNTAX, prislo %d", errors);
    CHECK(count_of(wire, "\r\n") == full + errors, "niektora odpoved je skratena");

    printf("  obnova komunikacie\n");
    wire_len = 0; wire[0] = '\0';
    uart_rx("STATUS\r\n");
    run_until_idle();
    expect_wire(STATUS_REPLY);
}

int main(void)
{
    printf("Testy USART cez prerusenia (serial_port + serial_service)\n");
    test_normal();
    test_rx_overflow();
    test_uart_error();
    test_error_byte_order();
    test_overflow_on_line_end();
    test_tx_full();
    test_tx_full_and_rx_overflow();
    printf("\nVysledok: %d kontrol, %d chyb\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
