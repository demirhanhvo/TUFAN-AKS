// AKS tarafının E22'ye (UART2) yazdığı baytları biriktirir — köprü testinde
// bu baytlar S3'ün UART RX'ine "geliyormuş" gibi TelLineAssembler'a beslenir.
#include <cstddef>
#include <string>

#include "driver/uart.h"

std::string g_e22_wire;

extern "C" int uart_write_bytes(uart_port_t, const void* src, size_t size) {
    g_e22_wire.append(static_cast<const char*>(src), size);
    return static_cast<int>(size);
}
