# 重编指定 XLEN 的预编译镜像，需要 RISC-V 交叉工具链。
CROSS ?= riscv64-unknown-elf-
XLEN ?= 64
ifeq ($(XLEN),64)
ABI := lp64
else ifeq ($(XLEN),32)
ABI := ilp32
else
$(error XLEN must be 32 or 64)
endif
OUT ?= prebuilt/rv$(XLEN)
FLAGS := -march=rv$(XLEN)ima_zicsr -mabi=$(ABI) -nostdlib -nostartfiles -Wl,--no-relax
STANDALONE := uart16550_echo kernel_interrupt
TEST_CASES := smoke csr atomic traps privilege interrupt
ifeq ($(XLEN),64)
TEST_CASES += sv39
endif
TEST_SOURCES := $(addprefix diff_,$(addsuffix .S,$(TEST_CASES))) diff_suite.S
TEST_OBJECTS := $(addprefix $(OUT)/,$(TEST_SOURCES:.S=.o))
STANDALONE_ELFS := $(addprefix $(OUT)/,$(addsuffix .elf,$(STANDALONE)))
PROGRAMS := $(OUT)/riscv_tests.elf $(STANDALONE_ELFS)

all: $(PROGRAMS)

$(OUT)/riscv_tests.elf: $(TEST_OBJECTS) link.ld
	$(CROSS)gcc $(FLAGS) -T link.ld $(TEST_OBJECTS) -o $@

$(STANDALONE_ELFS): $(OUT)/%.elf: $(OUT)/%.o link.ld
	$(CROSS)gcc $(FLAGS) -T link.ld $< -o $@

$(OUT)/%.o: %.S diff_common.h
	mkdir -p $(OUT)
	$(CROSS)gcc $(FLAGS) -c $< -o $@

clean:
	rm -f $(PROGRAMS) $(OUT)/*.o

.INTERMEDIATE: $(TEST_OBJECTS) $(STANDALONE_ELFS:.elf=.o)
.PHONY: all clean
