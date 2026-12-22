#ifndef __HARDWARESPI_H
#define __HARDWARESPI_H

void Hard_SPI_Init(void);
void Hard_SPI_Start(void);
void Hard_SPI_Stop(void);
uint8_t Hard_SPI_SwapByte(uint8_t ByteSend, uint8_t *precv);

#endif
