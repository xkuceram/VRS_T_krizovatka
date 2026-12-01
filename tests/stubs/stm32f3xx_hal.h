#ifndef STM32F3XX_HAL_STUB_H
#define STM32F3XX_HAL_STUB_H

/*
 * Nahrada HAL pre testy serial_port na PC (tests/test_serial_port.c).
 * Obsahuje iba to, co serial_port.c pouziva. Test sam vola callbacky
 * HAL_UART_RxCpltCallback / TxCpltCallback / ErrorCallback, ako by to
 * robila obsluha prerusenia USART2 na doske.
 */

#include <stdint.h>

typedef enum
{
    HAL_OK = 0,
    HAL_ERROR,
    HAL_BUSY,
    HAL_TIMEOUT
} HAL_StatusTypeDef;

typedef struct
{
    int id;
} UART_HandleTypeDef;

HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *huart, uint8_t *data, uint16_t size);
HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *huart, const uint8_t *data, uint16_t size);

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart);
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart);
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart);

/* na PC nie su prerusenia - zakazanie a povolenie nic nerobi */
static inline uint32_t __get_PRIMASK(void) { return 0U; }
static inline void __disable_irq(void) {}
static inline void __enable_irq(void) {}

#endif
