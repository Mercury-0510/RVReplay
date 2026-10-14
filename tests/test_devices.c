#include "test_util.h"
#include "system/memory.h"
#include "system/uart.h"
#include <unistd.h>

static void test_memory(void)
{
    SimMemory memory;
    CHECK(sim_memory_init(&memory, 0, 0) != 0);
    CHECK(sim_memory_init(&memory, 1, 4096) != 0);
    CHECK(sim_memory_init(&memory, 0, 4095) != 0);
    CHECK(sim_memory_init(&memory, UINT64_C(0xfffffffffffff000), 8192) != 0);
    CHECK(sim_memory_init(&memory, SIM_UART_BASE, 4096) != 0);
    CHECK(sim_memory_init(&memory, SIM_UART_BASE - 4096, 8192) != 0);

    CHECK(sim_memory_init(&memory, SIM_UART_BASE - 4096, 4096) == 0);
    sim_memory_end(&memory);
    CHECK(sim_memory_init(&memory, SIM_UART_BASE + 4096, 4096) == 0);
    sim_memory_end(&memory);

    CHECK(sim_memory_init(&memory, 0xfffff000u, 4096) == 0);
    SimBus bus = sim_memory_bus(&memory);
    uint64_t value = 0;
    CHECK(bus.read(bus.opaque, 0xfffffffcu, 4, &value) == 0 && value == 0);
    CHECK(bus.write(bus.opaque, 0xfffffffcu, 4, 0x87654321u) == 0);
    CHECK(bus.read(bus.opaque, 0xffffffffu, 1, &value) == 0 && value == 0x87);
    CHECK(bus.read(bus.opaque, 0xfffffffeu, 2, &value) == 0 && value == 0x8765);
    CHECK(bus.probe(bus.opaque, 0xfffffffcu, 4, 2) == 0);
    CHECK(bus.probe(bus.opaque, 0xffffffffu, 4, 0) != 0);
    CHECK(bus.probe(bus.opaque, 0xffffeffcu, 4, 0) != 0);
    CHECK(bus.probe(bus.opaque, 0, 4, 0) != 0);

    uint64_t reads = memory.reads, writes = memory.writes;
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 0) == 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 1) == 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 2) != 0);
    CHECK(bus.read(bus.opaque, SIM_UART_STATUS, 1, &value) != 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 2, 1) != 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 1, 4, 1) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 0, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 8, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 3) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE + SIM_UART_SIZE, 4, 0) != 0);
    CHECK(memory.reads == reads && memory.writes == writes);
    CHECK(memory.device_reads == 0 && memory.device_writes == 0);

    CHECK(sim_uart_receive(&memory.uart, 42) == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 4, 42) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_DATA, 4, &value) == 0);
    CHECK(value == 42 && memory.device_reads == 1 && memory.device_writes == 1);
    CHECK(memory.reads == reads + 1 && memory.writes == writes + 1);
    sim_memory_end(&memory);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 0) != 0);
    sim_memory_end(&memory);
    CHECK(sim_memory_init(&memory, UINT64_C(0x100000000), 4096) == 0);
    bus = sim_memory_bus(&memory);
    CHECK(bus.write(bus.opaque, memory.base + 8, 8, UINT64_C(0xfedcba9876543210)) == 0);
    CHECK(bus.read(bus.opaque, memory.base + 8, 8, &value) == 0 && value == UINT64_C(0xfedcba9876543210));
    CHECK(bus.probe(bus.opaque, memory.base, 8, 3) == 0);
    CHECK(bus.read(bus.opaque, memory.base + 4, 8, &value) != 0);
    CHECK(bus.read(bus.opaque, UINT64_MAX - 3, 8, &value) != 0);
    sim_memory_end(&memory);
    puts("RAM/MMIO: address boundaries, permissions and side effects passed");
}

static void test_timer(void)
{
    SimTimer timer;
    CHECK(sim_timer_init(&timer, 0) != 0);
    CHECK(sim_timer_init(&timer, 100) == 0);
    CHECK(timer.mtime == 0 && timer.mtimecmp == UINT64_MAX);
    sim_timer_advance(&timer, 99);
    CHECK(timer.mtime == 0 && !sim_timer_pending(&timer));
    sim_timer_advance(&timer, 201);
    CHECK(timer.mtime == 3 && timer.remainder == 0);

    SimTimer split = timer;
    sim_timer_advance(&timer, UINT64_MAX);
    sim_timer_advance(&split, UINT64_MAX - 99);
    sim_timer_advance(&split, 99);
    CHECK(timer.mtime == split.mtime && timer.remainder == split.remainder);

    SimMemory memory;
    CHECK(sim_memory_init(&memory, SIM_MTIMECMP, 4096) != 0);
    CHECK(sim_memory_init(&memory, SIM_MTIME & ~4095u, 4096) != 0);
    CHECK(sim_memory_init(&memory, 0x80000000u, 4096) == 0);
    SimBus bus = sim_memory_bus(&memory);
    uint64_t value;
    CHECK(bus.probe(bus.opaque, SIM_MTIME, 4, 2) != 0);
    CHECK(bus.read(bus.opaque, SIM_MTIME, 1, &value) != 0);
    CHECK(bus.read(bus.opaque, SIM_MTIME + 1, 4, &value) != 0);
    CHECK(bus.read(bus.opaque, SIM_MTIME + 8, 4, &value) != 0);
    CHECK(bus.write(bus.opaque, SIM_MTIMECMP + 4, 4, 0) == 0);
    CHECK(bus.write(bus.opaque, SIM_MTIMECMP, 4, 2) == 0);
    sim_timer_advance(&memory.timer, 199);
    CHECK(!sim_timer_pending(&memory.timer));
    sim_timer_advance(&memory.timer, 1);
    CHECK(sim_timer_pending(&memory.timer));
    CHECK(bus.read(bus.opaque, SIM_MTIME, 4, &value) == 0 && value == 2);

    CHECK(bus.probe(bus.opaque, SIM_MTIMECMP, 4, 0) == 0);
    CHECK(sim_timer_pending(&memory.timer));
    CHECK(bus.write(bus.opaque, SIM_MTIMECMP, 4, 3) == 0);
    CHECK(!sim_timer_pending(&memory.timer));
    CHECK(bus.write(bus.opaque, SIM_MTIME + 4, 4, 7) == 0);
    CHECK(bus.read(bus.opaque, SIM_MTIME, 4, &value) == 0 && value == 2);
    CHECK(bus.read(bus.opaque, SIM_MTIME + 4, 4, &value) == 0 && value == 7);
    CHECK(bus.write(bus.opaque, SIM_MTIME, 4, UINT32_MAX) == 0);
    sim_timer_advance(&memory.timer, 100);
    CHECK(memory.timer.mtime == (UINT64_C(8) << 32));
    memory.timer.mtime = UINT64_MAX;
    sim_timer_advance(&memory.timer, 100);
    CHECK(memory.timer.mtime == 0);
    CHECK(bus.write(bus.opaque, SIM_MTIME, 8, UINT64_C(0x123456789abcdef0)) == 0);
    CHECK(bus.read(bus.opaque, SIM_MTIME, 8, &value) == 0 && value == UINT64_C(0x123456789abcdef0));
    CHECK(bus.read(bus.opaque, SIM_MTIME + 4, 4, &value) == 0 && value == 0x12345678);
    CHECK(bus.write(bus.opaque, SIM_MTIMECMP, 8, UINT64_MAX) == 0);
    CHECK(bus.read(bus.opaque, SIM_MTIMECMP, 8, &value) == 0 && value == UINT64_MAX);
    CHECK(bus.probe(bus.opaque, SIM_MTIME + 4, 8, 0) != 0);
    sim_memory_end(&memory);
    puts("Machine timer: simulated time, MMIO halves and pending signal passed");
}

static void test_uart(void)
{
    SimUart uart;
    sim_uart_init(&uart);
    uint64_t value;
    CHECK(sim_uart_probe(SIM_UART_STATUS, 4, 1) != 0);
    CHECK(sim_uart_probe(SIM_UART_DATA, 4, 2) != 0);
    CHECK(sim_uart_probe(SIM_UART_DATA, 2, 0) != 0);
    FILE *output = tmpfile();
    CHECK(output != NULL);
    int pipefd[2];
    CHECK(pipe(pipefd) == 0);
    sim_uart_attach(&uart, pipefd[0], output);
    sim_uart_poll(&uart);
    CHECK(uart.count == 0 && !uart.eof);
    CHECK(write(pipefd[1], "Hi\n", 3) == 3);
    close(pipefd[1]);
    sim_uart_poll(&uart);
    CHECK(uart.count == 3);
    CHECK(sim_uart_probe(SIM_UART_DATA, 1, 0) == 0 && uart.count == 3);
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(sim_uart_read(&uart, SIM_UART_STATUS, &value) == 0 && (value & UART_RX_READY));
        CHECK(sim_uart_read(&uart, SIM_UART_DATA, &value) == 0);
        CHECK(sim_uart_write(&uart, value) == 0);
    }
    sim_uart_poll(&uart);
    CHECK(sim_uart_read(&uart, SIM_UART_STATUS, &value) == 0);
    CHECK(value == (UART_TX_READY | UART_RX_EOF));
    rewind(output);
    CHECK(fgetc(output) == 'H' && fgetc(output) == 'i' && fgetc(output) == '\n');
    CHECK(fgetc(output) == EOF);
    for (unsigned i = 0; i < UART_RX_CAPACITY; ++i) CHECK(sim_uart_receive(&uart, (uint8_t)i) == 0);
    CHECK(sim_uart_receive(&uart, 0) != 0);
    for (unsigned i = 0; i < UART_RX_CAPACITY; ++i) {
        CHECK(sim_uart_read(&uart, SIM_UART_DATA, &value) == 0 && value == (uint8_t)i);
    }
    close(pipefd[0]);
    fclose(output);
    puts("UART: nonblocking input, EOF, output, FIFO and permissions passed");
}

int main(void)
{
    test_memory(); test_timer(); test_uart();
    return 0;
}
