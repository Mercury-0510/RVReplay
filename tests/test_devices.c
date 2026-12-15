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
    CHECK(sim_memory_init(&memory, SIM_VIRTIO_BASE, 4096) != 0);
    CHECK(sim_memory_init(&memory, SIM_VIRTIO_BASE + 4096, 4096) == 0);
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
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 1, 0) == 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 1, 1) == 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 2) != 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 4, &value) != 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 2, 1) != 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 1, 4, 1) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 0, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 8, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 4, 3) != 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE + SIM_UART_SIZE, 4, 0) != 0);
    CHECK(memory.reads == reads && memory.writes == writes);
    CHECK(memory.device_reads == 0 && memory.device_writes == 0);

    CHECK(sim_uart_receive(&memory.uart, 42) == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 1, 42) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 1, &value) == 0);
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
    const uint64_t pattern = UINT64_C(0xfedcba9876543210);
    for (unsigned width = 1; width <= 8; width *= 2)
    {
        uint64_t address = memory.base + memory.size - width;
        CHECK(bus.probe(bus.opaque, address, width, 3) == 0);
        CHECK(bus.write(bus.opaque, address, width, pattern) == 0);
        for (unsigned i = 0; i < width; ++i)
            CHECK(memory.ram[memory.size - width + i] == (uint8_t)(pattern >> (i * 8)));
        CHECK(bus.read(bus.opaque, address, width, &value) == 0);
        CHECK(value == (pattern & (UINT64_MAX >> (64 - width * 8))));
    }
    CHECK(memory.reads == 5 && memory.writes == 5);
    CHECK(!memory.device_reads && !memory.device_writes);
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

    const uint32_t dividers[] = {1, 3, 100, UINT32_MAX};
    for (unsigned i = 0; i < sizeof(dividers) / sizeof(dividers[0]); ++i)
    {
        SimTimer single, batch;
        CHECK(sim_timer_init(&single, dividers[i]) == 0);
        single.mtime = UINT64_MAX;
        single.remainder = dividers[i] - 1;
        batch = single;
        for (unsigned cycle = 0; cycle < 513; ++cycle)
            sim_timer_advance(&single, 1);
        sim_timer_advance(&batch, 513);
        CHECK(batch.mtime == single.mtime && batch.remainder == single.remainder);
    }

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
    CHECK(sim_uart_probe(SIM_UART_BASE + 5, 4, 0) != 0);
    CHECK(sim_uart_probe(SIM_UART_BASE, 4, 2) != 0);
    CHECK(sim_uart_probe(SIM_UART_BASE, 2, 0) != 0);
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
    CHECK(sim_uart_probe(SIM_UART_BASE, 1, 0) == 0 && uart.count == 3);
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(sim_uart_read(&uart, SIM_UART_BASE + 5, &value) == 0 && (value & UART_LSR_DR));
        CHECK(sim_uart_read(&uart, SIM_UART_BASE, &value) == 0);
        CHECK(sim_uart_write(&uart, SIM_UART_BASE, value) == 0);
    }
    sim_uart_poll(&uart);
    CHECK(sim_uart_read(&uart, SIM_UART_BASE + 5, &value) == 0);
    CHECK(uart.eof);
    CHECK(value == (UART_LSR_THRE | UART_LSR_TEMT));
    rewind(output);
    CHECK(fgetc(output) == 'H' && fgetc(output) == 'i' && fgetc(output) == '\n');
    CHECK(fgetc(output) == EOF);
    for (unsigned i = 0; i < UART_RX_CAPACITY; ++i) CHECK(sim_uart_receive(&uart, (uint8_t)i) == 0);
    CHECK(sim_uart_receive(&uart, 0) != 0);
    for (unsigned i = 0; i < UART_RX_CAPACITY; ++i) {
        CHECK(sim_uart_read(&uart, SIM_UART_BASE, &value) == 0 && value == (uint8_t)i);
    }
    close(pipefd[0]);
    fclose(output);
    puts("UART: nonblocking input, EOF, output, FIFO and permissions passed");
}

static void test_uart16550(void)
{
    SimMemory memory;
    CHECK(sim_memory_init(&memory, BASE, 4096) == 0);
    SimUart *uart = &memory.uart;
    SimBus bus = sim_memory_bus(&memory);
    FILE *output = tmpfile();
    CHECK(output != NULL);
    sim_uart_attach(uart, -1, output);
    uint64_t value;
    for (unsigned offset = 0; offset < 8; ++offset) {
        CHECK(bus.probe(bus.opaque, SIM_UART_BASE + offset, 1, 0) == 0);
        CHECK(bus.probe(bus.opaque, SIM_UART_BASE + offset, 1, 1) == 0);
        CHECK(bus.probe(bus.opaque, SIM_UART_BASE + offset, 1, 2) != 0);
        CHECK(bus.probe(bus.opaque, SIM_UART_BASE + offset, 1, 3) != 0);
    }
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 4, &value) != 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 2, 0) != 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 8, 1, &value) != 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 5, 1, &value) == 0 && value == 0x60);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 2, 1, &value) == 0 && value == 1);

    /* xv6 uartinit: IER, DLAB, divisor, 8N1, FIFO reset, IER. */
    CHECK(sim_uart_receive(uart, 'x') == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 1, 1, 0) == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 3, 1, 0x80) == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 1, 3) == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 1, 1, 0) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 1, &value) == 0 && value == 3);
    CHECK(uart->count == 1 && ftell(output) == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 1, 1, 0x12) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 1, 1, &value) == 0 && value == 0x12);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 3, 1, 3) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 1, 1, &value) == 0 && value == 0);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 2, 1, 7) == 0);
    CHECK(uart->count == 0 && uart->fcr == 1);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 1, 1, 0xff) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 1, 1, &value) == 0 && value == 0x0f);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 2, 1, &value) == 0 && value == 0xc2);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 2, 1, &value) == 0 && value == 0xc1);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 7, 1, 0xa5) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 7, 1, &value) == 0 && value == 0xa5);
    CHECK(bus.write(bus.opaque, SIM_UART_BASE + 4, 1, 3) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 4, 1, &value) == 0 && value == 3);
    CHECK(ftell(output) == 0); /* 配置寄存器的写入不能输出字符。 */

    CHECK(sim_uart_receive(uart, 0) == 0);
    CHECK(sim_uart_receive(uart, 'A') == 0);
    CHECK(bus.probe(bus.opaque, SIM_UART_BASE, 1, 0) == 0 && uart->count == 2);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 5, 1, &value) == 0 && value == 0x61);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 1, &value) == 0 && value == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 1, &value) == 0 && value == 'A');
    CHECK(bus.write(bus.opaque, SIM_UART_BASE, 1, value) == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE, 1, &value) == 0 && value == 0);
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 5, 1, &value) == 0 && value == 0x60);
    uart->eof = 1;
    CHECK(bus.read(bus.opaque, SIM_UART_BASE + 5, 1, &value) == 0 && value == 0x60);
    rewind(output);
    CHECK(fgetc(output) == 'A' && fgetc(output) == EOF);
    fclose(output);
    sim_memory_end(&memory);
    puts("16550 console: xv6 init, divisor aliases, FIFO reset, status and byte MMIO passed");
}

int main(void)
{
    test_memory(); test_timer(); test_uart(); test_uart16550();
    return 0;
}
