#ifndef SERIAL_SERVICE_H
#define SERIAL_SERVICE_H

/*
 * Obsluha terminalu v hlavnej slucke: prijate znaky zo serial_port posiela
 * protokolu (traffic_serial) a jeho odpovede zapisuje spat do serial_port.
 *
 * Novy znak sa spracuje iba vtedy, ked je v TX buffri miesto na celu odpoved
 * (TRAFFIC_SERIAL_REPLY_MAX). Odpoved sa preto nikdy neskrati. Kym je TX buffer
 * plny, prijate znaky cakaju v RX buffri.
 */

/* Volat v kazdom prechode hlavnej slucky (po TrafficFsm_Update). */
void SerialService_Poll(void);

#endif
