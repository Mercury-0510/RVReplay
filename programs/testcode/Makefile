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
FLAGS := -march=rv$(XLEN)ima -mabi=$(ABI) -nostdlib -nostartfiles -Wl,--no-relax

all: $(OUT)/diff_smoke.elf $(OUT)/uart_echo.elf

$(OUT)/%.elf: %.S link.ld
	mkdir -p $(OUT)
	$(CROSS)gcc $(FLAGS) -c $< -o $(OUT)/$*.o
	$(CROSS)gcc $(FLAGS) -T link.ld $(OUT)/$*.o -o $@
	rm -f $(OUT)/$*.o

clean:
	rm -f $(OUT)/diff_smoke.elf $(OUT)/uart_echo.elf $(OUT)/*.o

.PHONY: all clean
