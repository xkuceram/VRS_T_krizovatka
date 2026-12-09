#ifndef SERIAL_PORT_H
#define SERIAL_PORT_H

/*
 * Hardverova vrstva seriovej linky (USART2 cez ST-LINK, 9600 8N1).
 *
 * Prijem aj odosielanie bezia cez prerusenia a dva kruhove buffery:
 *   - prerusenie po prijati bajtu ho ulozi do RX buffera a hned spusti prijem dalsieho,
 *   - hlavna slucka si bajty vybera cez SerialPort_Read,
 *   - odpoved sa zapise do TX buffera (SerialPort_Write) a odosiela sa na pozadi,
 *     hlavna slucka na odoslanie necaka.
 *
 * Strata dat pri prijme (plny RX buffer alebo chyba UART, napr. pretecenie ORE
 * ci chyba ramca FE) sa nezamlci. Do RX buffera sa na miesto straty vlozi
 * znacka SERIAL_PORT_RX_LOST a zvysok poskodeneho riadka sa zahodi az po
 * najblizsi koniec riadka (CR alebo LF). Ak bol strateny alebo chybny bajt
 * sam koncom riadka, riadok tym skoncil a dalsi prikaz sa prijme normalne.
 * Bajt s chybou UART sa nikdy nezaradi ako platny znak. Prijem tak pokracuje
 * od hranice riadka a z poskodeneho prikazu nemoze vzniknut iny platny prikaz.
 *
 * Index, ktory meni prerusenie a cita hlavna slucka (alebo naopak), je "volatile".
 * Kazdy index zapisuje iba jedna strana, preto netreba zakazovat prerusenia
 * okrem kratkeho spustenia odosielania v SerialPort_Write.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "stm32f3xx_hal.h"

#define SERIAL_PORT_RX_SIZE  64U    /* prijimaci buffer [polozky], musi byt mocnina 2 */
#define SERIAL_PORT_TX_SIZE  256U   /* vysielaci buffer [B], musi byt mocnina 2 */

/* Vysledok citania z RX buffera */
typedef enum
{
    SERIAL_PORT_RX_EMPTY = 0,       /* nic neprislo */
    SERIAL_PORT_RX_CHAR,            /* platny znak v *c */
    SERIAL_PORT_RX_LOST             /* tu sa stratili data, rozpracovany riadok je neplatny */
} SerialPortRx;

/* Spusti prijem cez prerusenie. Volat po MX_USART2_UART_Init a po TrafficSerial_Init. */
void SerialPort_Init(UART_HandleTypeDef *huart);

/* Vyberie jednu polozku z RX buffera. Volat z hlavnej slucky. */
SerialPortRx SerialPort_Read(char *c);

/* Volne miesto v TX buffri [B] */
size_t SerialPort_TxFree(void);

/*
 * Zaradi data na odoslanie. Neblokuje. Zapise vsetko alebo nic:
 * ak sa cele data nezmestia, nezapise ani jeden bajt a vrati false.
 */
bool SerialPort_Write(const char *data, size_t len);

/* Pocet strat pri prijme (plny buffer alebo chyba UART) - na ladenie */
uint32_t SerialPort_RxLostCount(void);

#endif
