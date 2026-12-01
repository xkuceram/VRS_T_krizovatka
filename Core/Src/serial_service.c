#include "serial_service.h"
#include "serial_port.h"
#include "traffic_serial.h"

#if SERIAL_PORT_TX_SIZE < TRAFFIC_SERIAL_REPLY_MAX
#error "TX buffer musi pojat aspon jednu celu odpoved"
#endif

void SerialService_Poll(void)
{
    char c = '\0';

    /* znak sa vyberie z RX buffera, len ak sa cela pripadna odpoved zmesti do TX */
    while (SerialPort_TxFree() >= TRAFFIC_SERIAL_REPLY_MAX)
    {
        char reply[TRAFFIC_SERIAL_REPLY_MAX];
        size_t n;
        const SerialPortRx rx = SerialPort_Read(&c);

        if (rx == SERIAL_PORT_RX_EMPTY)
        {
            break;
        }
        if (rx == SERIAL_PORT_RX_LOST)
        {
            n = TrafficSerial_LineLost(reply, sizeof reply);    /* poskodeny riadok -> ERR SYNTAX */
        }
        else
        {
            n = TrafficSerial_PutChar(c, reply, sizeof reply);
        }

        if (n > 0U)
        {
            /* miesto bolo overene pred citanim, zapis sa preto vzdy podari cely */
            (void)SerialPort_Write(reply, n);
        }
    }
}
