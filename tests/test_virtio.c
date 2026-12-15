#include "test_util.h"
#include "core/csr.h"
#include "system/machine.h"
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static SimMemory memory;
static SimMachine machine;
static char disk_path[64];
static unsigned cases;
static uint64_t base = BASE;

#define DESC (base + 0x1000)
#define AVAIL (base + 0x2000)
#define USED (base + 0x3000)
#define HEADER (base + 0x4000)
#define DATA (base + 0x5000)
#define STATUS (base + 0x6000)

static void write_bus(uint64_t address, unsigned width, uint64_t value)
{
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.write(bus.opaque, address, width, value) == 0);
}

static uint64_t read_bus(uint64_t address, unsigned width)
{
    SimBus bus = sim_memory_bus(&memory);
    uint64_t value;
    CHECK(bus.read(bus.opaque, address, width, &value) == 0);
    return value;
}

static void reg_write(unsigned offset, uint32_t value)
{
    write_bus(SIM_VIRTIO_BASE + offset, 4, value);
}

static uint64_t reg_read(unsigned offset)
{
    return read_bus(SIM_VIRTIO_BASE + offset, 4);
}

static void reset(int readonly)
{
    sim_memory_end(&memory);
    if (*disk_path)
        CHECK(unlink(disk_path) == 0);
    strcpy(disk_path, "/tmp/riscv-sim-virtio-XXXXXX");
    int fd = mkstemp(disk_path);
    CHECK(fd >= 0);
    uint8_t sector[512];
    for (unsigned i = 0; i < 8; ++i)
    {
        memset(sector, 0x31 + i, sizeof(sector));
        CHECK(write(fd, sector, sizeof(sector)) == sizeof(sector));
    }
    CHECK(close(fd) == 0);
    CHECK(sim_memory_init(&memory, base, 2 * 1024 * 1024) == 0);
    CHECK(sim_virtio_open(&memory.disk, disk_path, readonly) == 0);
    sim_machine_init(&machine, &memory, &(SimMachineSetup){
        .base = base, .entry = base, .config = {.unrestricted_fetch = 1}});
    write_bus(base, 4, jal(0, 0));
    cases++;
}

static void address_reg(unsigned offset, uint64_t address)
{
    reg_write(offset, (uint32_t)address);
    reg_write(offset + 4, (uint32_t)(address >> 32));
}

static void negotiate(uint64_t features)
{
    reg_write(0x070, 1);
    reg_write(0x070, 3);
    reg_write(0x024, 0);
    reg_write(0x020, (uint32_t)features);
    reg_write(0x024, 1);
    reg_write(0x020, (uint32_t)(features >> 32));
    reg_write(0x070, 11);
}

static void configure(void)
{
    reg_write(0x030, 0);
    reg_write(0x038, VIRTIO_QUEUE_MAX);
    address_reg(0x080, DESC);
    address_reg(0x090, AVAIL);
    address_reg(0x0a0, USED);
    reg_write(0x044, 1);
    reg_write(0x070, 15);
    CHECK(reg_read(0x070) == 15 && reg_read(0x044) == 1);
}

static void ready(int readonly)
{
    reset(readonly);
    negotiate(VIRTIO_F_VERSION_1 | VIRTIO_BLK_F_FLUSH);
    configure();
}

static void descriptor(unsigned id, uint64_t address, unsigned length, unsigned flags,
                       unsigned next)
{
    write_bus(DESC + id * 16, 8, address);
    write_bus(DESC + id * 16 + 8, 4, length);
    write_bus(DESC + id * 16 + 12, 2, flags);
    write_bus(DESC + id * 16 + 14, 2, next);
}

static void prepare(unsigned type, uint64_t sector, unsigned size)
{
    write_bus(HEADER, 4, type);
    write_bus(HEADER + 8, 8, sector);
    descriptor(0, HEADER, 16, 1, 1);
    descriptor(1, DATA, size, type == 0 ? 3 : 1, 2);
    descriptor(2, STATUS, 1, 2, 0);
    write_bus(STATUS, 1, 255);
}

static void submit(unsigned head)
{
    uint16_t idx = (uint16_t)read_bus(AVAIL + 2, 2);
    write_bus(AVAIL + 4 + (idx % VIRTIO_QUEUE_MAX) * 2, 2, head);
    write_bus(AVAIL + 2, 2, (uint16_t)(idx + 1));
    reg_write(0x050, 0);
}

static void test_registers_and_negotiation(void)
{
    reset(0);
    SimBus bus = sim_memory_bus(&memory);
    CHECK(reg_read(0) == 0x74726976 && reg_read(4) == 2 && reg_read(8) == 2);
    CHECK(reg_read(12) == 0x554d4551 && reg_read(0x034) == 8);
    CHECK(read_bus(SIM_VIRTIO_BASE + 0x100, 8) == 8);
    CHECK(read_bus(SIM_VIRTIO_BASE + 0x100, 1) == 8);
    CHECK(read_bus(SIM_VIRTIO_BASE + 0x104, 4) == 0);
    CHECK(read_bus(SIM_VIRTIO_BASE + 0x10c, 4) == VIRTIO_QUEUE_MAX - 2);
    CHECK(read_bus(SIM_VIRTIO_BASE + 0x10f, 1) == 0);
    CHECK(bus.probe(bus.opaque, SIM_VIRTIO_BASE + 0x110, 1, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_VIRTIO_BASE, 8, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_VIRTIO_BASE + 1, 4, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_VIRTIO_BASE + 0x050, 4, 2) != 0);
    CHECK(bus.probe(bus.opaque, SIM_VIRTIO_BASE + 0x050, 4, 3) != 0);
    CHECK(bus.probe(bus.opaque, SIM_VIRTIO_BASE + 0xffc, 4, 0) != 0);
    CHECK(sim_memory_init(&(SimMemory){0}, SIM_VIRTIO_BASE, 4096) != 0);
    reg_write(0x014, 1);
    CHECK(reg_read(0x010) == 1);
    reg_write(0x014, 2);
    CHECK(reg_read(0x010) == 0);
    negotiate(0);
    CHECK(!(reg_read(0x070) & VIRTIO_FEATURES_OK));
    reg_write(0x070, 0);
    negotiate(VIRTIO_F_VERSION_1 | (UINT64_C(1) << 40));
    CHECK(!(reg_read(0x070) & VIRTIO_FEATURES_OK));
    reg_write(0x070, 0);
    negotiate(VIRTIO_F_VERSION_1);
    configure();
    reg_write(0x020, UINT32_MAX);
    reg_write(0x038, 1);
    address_reg(0x080, SIM_UART_BASE);
    CHECK(memory.disk.state.features == VIRTIO_F_VERSION_1);
    CHECK(memory.disk.state.queue_num == 8 && memory.disk.state.desc == DESC);
    reg_write(0x030, 1);
    CHECK(reg_read(0x034) == 0 && reg_read(0x044) == 0);
    reg_write(0x070, 0);
    CHECK(!memory.disk.state.queue_ready && !sim_virtio_irq(&memory.disk));
    CHECK(!memory.disk.state.desc && !memory.disk.state.features && memory.disk.sectors == 8);
    CHECK(sim_virtio_close(&memory.disk) == 0 && reg_read(8) == 0);
    CHECK(sim_virtio_open(&memory.disk, disk_path, 1) == 0);
    CHECK(reg_read(0x010) & VIRTIO_BLK_F_RO);
}

static void test_read_write_and_interrupt(void)
{
    ready(0);
    prepare(0, 1, 512);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 0 && read_bus(DATA, 8) == UINT64_C(0x3232323232323232));
    CHECK(read_bus(USED + 2, 2) == 1 && read_bus(USED + 4, 4) == 0);
    CHECK(read_bus(USED + 8, 4) == 513 && memory.disk.reads == 1 && reg_read(0x060) == 1);
    reg_write(0x050, 0);
    CHECK(memory.disk.reads == 1); /* No replay of an already consumed ring entry. */
    write_bus(SIM_PLIC_BASE + 4, 4, 1);
    write_bus(SIM_PLIC_ENABLE(1), 4, 2);
    sim_machine_step(&machine);
    CHECK(csr_interrupt_pending(&machine.cpu) & MIP_SEIP);
    CHECK(read_bus(SIM_PLIC_CLAIM(1), 4) == 1);
    reg_write(0x064, 1);
    sim_machine_step(&machine);
    write_bus(SIM_PLIC_CLAIM(1), 4, 1);
    CHECK(!sim_plic_pending(&memory.plic, 1) && !sim_virtio_irq(&memory.disk));

    prepare(1, 7, 512);
    memset(memory.ram + (DATA - base), 0xab, 512);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 0 && memory.disk.writes == 1);
    CHECK(read_bus(USED + 16, 4) == 1); /* OUT used length includes only status. */
    CHECK(sim_virtio_close(&memory.disk) == 0);
    FILE *image = fopen(disk_path, "rb");
    CHECK(image && fseek(image, 7 * 512, SEEK_SET) == 0 && fgetc(image) == 0xab);
    CHECK(fclose(image) == 0);
    CHECK(sim_virtio_open(&memory.disk, disk_path, 0) == 0);
    negotiate(VIRTIO_F_VERSION_1 | VIRTIO_BLK_F_FLUSH);
    configure();
    write_bus(HEADER, 4, 4);
    descriptor(0, HEADER, 16, 1, 2);
    descriptor(2, STATUS, 1, 2, 0);
    write_bus(AVAIL + 2, 2, 0);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 0);
}

static void test_request_errors(void)
{
    const struct { unsigned type; uint64_t sector; unsigned size, expected; } cases_to_run[] = {
        {0, 8, 512, 1}, {1, UINT64_MAX, 512, 1}, {0, 0, 511, 1}, {8, 0, 512, 2}
    };
    for (unsigned i = 0; i < sizeof(cases_to_run) / sizeof(cases_to_run[0]); ++i)
    {
        ready(0);
        prepare(cases_to_run[i].type, cases_to_run[i].sector, cases_to_run[i].size);
        submit(0);
        CHECK(read_bus(STATUS, 1) == cases_to_run[i].expected);
        CHECK(read_bus(USED + 2, 2) == 1 && read_bus(USED + 8, 4) == 1);
        CHECK(!memory.disk.failed && !memory.disk.reads && !memory.disk.writes);
    }
    ready(1);
    prepare(1, 0, 512);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 1 && memory.disk.writes == 0);
    ready(0);
    prepare(0, 0, 512);
    descriptor(1, DATA, 512, 1, 2); /* IN data must be device-writable. */
    submit(0);
    CHECK(read_bus(STATUS, 1) == 1 && read_bus(DATA, 8) == 0);
    ready(0);
    prepare(0, 0, VIRTIO_SEGMENT_MAX + 512);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 1);
    ready(0);
    prepare(0, 0, 512);
    CHECK(truncate(disk_path, 0) == 0);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 1 && memory.disk.failed && read_bus(DATA, 8) == 0);
}

static void test_bad_queues(void)
{
    for (unsigned i = 0; i < 7; ++i)
    {
        reset(0);
        negotiate(VIRTIO_F_VERSION_1);
        reg_write(0x038, i == 0 ? 0 : i == 1 ? 3 : i == 2 ? 16 : 8);
        address_reg(0x080, i == 3 ? DESC + 1 : i == 6 ? base + memory.size : DESC);
        address_reg(0x090, i == 4 ? AVAIL + 1 : AVAIL);
        address_reg(0x0a0, i == 5 ? USED + 2 : USED);
        reg_write(0x044, 1);
        CHECK(reg_read(0x070) & VIRTIO_NEEDS_RESET);
        CHECK(reg_read(0x060) == 2);
        reg_write(0x070, 0);
        CHECK(!sim_virtio_irq(&memory.disk) && !memory.disk.state.queue_ready);
    }
    for (unsigned i = 0; i < 6; ++i)
    {
        ready(0);
        prepare(0, 0, 512);
        if (i == 0) descriptor(0, HEADER, 16, 1, 0); /* Cycle. */
        if (i == 1) descriptor(0, HEADER, 16, 1, 8); /* Invalid next. */
        if (i == 2) descriptor(1, SIM_UART_BASE, 512, 3, 2); /* No DMA into MMIO. */
        if (i == 3) descriptor(0, HEADER, 16, 5, 1); /* Unnegotiated indirect descriptor. */
        if (i == 4) descriptor(2, STATUS, 1, 0, 0); /* Status is not writable. */
        if (i == 5) descriptor(0, HEADER, 16, 3, 1); /* Header is writable. */
        submit(0);
        CHECK(reg_read(0x070) & VIRTIO_NEEDS_RESET);
        CHECK(read_bus(STATUS, 1) == 255 && read_bus(USED + 2, 2) == 0);
        CHECK(!memory.disk.dma_writes && !memory.disk.failed && !memory.uart.count);
    }
    ready(0);
    write_bus(AVAIL + 2, 2, 9);
    reg_write(0x050, 0);
    CHECK(reg_read(0x070) & VIRTIO_NEEDS_RESET);
}

static void test_scatter_and_wrap(void)
{
    ready(0);
    prepare(0, 0, 512);
    descriptor(1, DATA, 256, 3, 2);
    descriptor(2, DATA + 256, 256, 3, 3);
    descriptor(3, STATUS, 1, 2, 0);
    write_bus(AVAIL, 2, 1); /* Suppress used notifications. */
    memory.disk.state.last_avail = UINT16_MAX;
    memory.disk.state.used_idx = UINT16_MAX;
    write_bus(AVAIL + 2, 2, UINT16_MAX);
    submit(0);
    CHECK(!sim_virtio_irq(&memory.disk) && read_bus(USED + 2, 2) == 0);
    CHECK(read_bus(STATUS, 1) == 0 && read_bus(USED + 4 + 7 * 8 + 4, 4) == 513);
    CHECK(read_bus(DATA, 8) == UINT64_C(0x3131313131313131));
    CHECK(read_bus(DATA + 504, 8) == UINT64_C(0x3131313131313131));
    base = UINT64_C(0x100000000);
    ready(0);
    prepare(0, 2, 512);
    submit(0);
    CHECK(read_bus(STATUS, 1) == 0 && read_bus(DATA, 8) == UINT64_C(0x3333333333333333));
    base = BASE;
}

static void test_batch_and_pre_driver_ok(void)
{
    ready(0);
    prepare(0, 0, 512);
    descriptor(3, HEADER, 16, 1, 4);
    descriptor(4, DATA + 512, 512, 3, 5);
    descriptor(5, STATUS + 1, 1, 2, 0);
    write_bus(STATUS + 1, 1, 255);
    write_bus(AVAIL + 4, 2, 0);
    write_bus(AVAIL + 6, 2, 3);
    write_bus(AVAIL + 2, 2, 2);
    reg_write(0x050, 0);
    CHECK(read_bus(USED + 2, 2) == 2 && memory.disk.reads == 2);
    CHECK(read_bus(USED + 4, 4) == 0 && read_bus(USED + 12, 4) == 3);
    CHECK(read_bus(STATUS, 2) == 0 && read_bus(DATA + 512, 4) == 0x31313131);
    reg_write(0x064, 2);
    CHECK(reg_read(0x060) == 1);
    reg_write(0x064, 1);
    CHECK(!sim_virtio_irq(&memory.disk));

    ready(0);
    prepare(0, 0, 512);
    memory.disk.state.status &= ~VIRTIO_DRIVER_OK;
    submit(0);
    CHECK(read_bus(STATUS, 1) == 255 && !memory.disk.dma_writes);
    reg_write(0x070, 15);
    reg_write(0x050, 0);
    CHECK(read_bus(STATUS, 1) == 0 && memory.disk.reads == 1);
}

static void test_commit_and_reservation(void)
{
    ready(0);
    prepare(0, 0, 512);
    write_bus(AVAIL + 4, 2, 0);
    write_bus(AVAIL + 2, 2, 1);
    write_bus(base, 4, amo(2, 3, 1, 0, 0));
    write_bus(base + 4, 4, store(2, 0, 4, 0));
    write_bus(base + 8, 4, amo(3, 5, 1, 2, 0));
    machine.cpu.regs[1] = DATA;
    machine.cpu.regs[2] = 7;
    machine.cpu.regs[4] = SIM_VIRTIO_BASE + 0x050;
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = base + 8;
    CHECK(sim_machine_run(&machine, 200) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[5] == 1 && memory.disk.reads == 1);
    CHECK(read_bus(DATA, 4) == 0x31313131);

    ready(0);
    prepare(1, 0, 512);
    write_bus(AVAIL + 4, 2, 0);
    write_bus(AVAIL + 2, 2, 1);
    write_bus(base, 4, jal(0, 8));
    write_bus(base + 4, 4, store(2, 0, 4, 0));
    write_bus(base + 8, 4, imm(0x13, 7, 0, 0, 42));
    machine.cpu.regs[4] = SIM_VIRTIO_BASE + 0x050;
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = base + 8;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(!memory.disk.writes && !memory.disk.dma_writes && read_bus(USED + 2, 2) == 0);
}

static void test_backend_validation(void)
{
    reset(0);
    CHECK(sim_virtio_close(&memory.disk) == 0);
    CHECK(sim_virtio_open(&memory.disk, "/no/such/disk", 0) != 0);
    CHECK(sim_virtio_open(&memory.disk, "/tmp", 1) != 0);
    CHECK(truncate(disk_path, 1) == 0);
    CHECK(sim_virtio_open(&memory.disk, disk_path, 0) != 0);
    CHECK(truncate(disk_path, 0) == 0);
    CHECK(sim_virtio_open(&memory.disk, disk_path, 0) != 0);
    CHECK(unlink(disk_path) == 0 && mkfifo(disk_path, 0600) == 0);
    CHECK(sim_virtio_open(&memory.disk, disk_path, 1) != 0);
}

int main(void)
{
    test_registers_and_negotiation();
    test_read_write_and_interrupt();
    test_request_errors();
    test_bad_queues();
    test_scatter_and_wrap();
    test_batch_and_pre_driver_ok();
    test_commit_and_reservation();
    test_backend_validation();
    sim_memory_end(&memory);
    CHECK(unlink(disk_path) == 0);
    printf("VirtIO: %u directed configurations passed (RV%d)\n", cases, RISCV_XLEN);
    return 0;
}
