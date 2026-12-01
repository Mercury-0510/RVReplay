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
PROGRAMS := diff_smoke uart16550_echo diff_csr diff_atomic diff_traps diff_privilege diff_interrupt
PROGRAMS += kernel_interrupt
ifeq ($(XLEN),64)
PROGRAMS += diff_sv39
endif

all: $(addprefix $(OUT)/,$(addsuffix .elf,$(PROGRAMS)))

$(OUT)/%.elf: %.S link.ld diff_common.h
	mkdir -p $(OUT)
	$(CROSS)gcc $(FLAGS) -c $< -o $(OUT)/$*.o
	$(CROSS)gcc $(FLAGS) -T link.ld $(OUT)/$*.o -o $@
	rm -f $(OUT)/$*.o

clean:
	rm -f $(addprefix $(OUT)/,$(addsuffix .elf,$(PROGRAMS))) $(OUT)/*.o

.PHONY: all clean
