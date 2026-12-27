VERILATOR ?= verilator
CC ?= cc
XLEN ?= 32
ifeq ($(XLEN),64)
BUILD := $(abspath ../build/hdl64)
LIMIT := 65'd256
RESET := 64'h180000000
else ifeq ($(XLEN),32)
BUILD := $(abspath ../build/hdl)
LIMIT := 33'd256
RESET := 32'h80000000
else
$(error XLEN must be 32 or 64)
endif
CORE := ../src/core
CORE_SRC := $(wildcard $(CORE)/*.c)
CORE_OBJ := $(patsubst $(CORE)/%.c,$(BUILD)/%.o,$(CORE_SRC))
CORE_HDR := $(wildcard $(CORE)/*.h)

.PHONY: test
test: $(BUILD)/compare/Vrv32ima $(BUILD)/timing/Vrv32ima
	$(BUILD)/compare/Vrv32ima
	$(BUILD)/timing/Vrv32ima --wait-and-forward

$(BUILD)/%.o: $(CORE)/%.c $(CORE_HDR)
	mkdir -p $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DRISCV_XLEN=$(XLEN) -DENABLE_TRACE=0 -c $< -o $@

$(BUILD)/compare/Vrv32ima: rv32ima.sv test_cpu.cpp $(CORE_OBJ) Makefile
	mkdir -p $(BUILD)/compare
	$(VERILATOR) --cc --exe --build --top-module rv32ima -GXLEN=$(XLEN) "-GRESET_PC=$(RESET)" "-GDATA_LIMIT=$(LIMIT)" "-GFORWARD=1'b1" "-GWB_BYPASS=1'b1" --Mdir $(BUILD)/compare \
		-CFLAGS "-std=c++17 -DRISCV_XLEN=$(XLEN) -I$(abspath $(CORE))" \
		-LDFLAGS "$(CORE_OBJ)" $(abspath rv32ima.sv test_cpu.cpp)

$(BUILD)/timing/Vrv32ima: rv32ima.sv test_cpu.cpp $(CORE_OBJ) Makefile
	mkdir -p $(BUILD)/timing
	$(VERILATOR) --cc --exe --build --top-module rv32ima -GXLEN=$(XLEN) "-GRESET_PC=$(RESET)" "-GDATA_LIMIT=$(LIMIT)" --Mdir $(BUILD)/timing \
		"-GFORWARD=1'b1" -GMUL_CYCLES=3 -GDIV_CYCLES=32 \
		-CFLAGS "-std=c++17 -DRISCV_XLEN=$(XLEN) -I$(abspath $(CORE))" \
		-LDFLAGS "$(CORE_OBJ)" $(abspath rv32ima.sv test_cpu.cpp)

.PHONY: report
report: $(BUILD)/compare/Vrv32ima $(BUILD)/timing/Vrv32ima
	@status=0; HDL_TRACE=1 $< > $(BUILD)/trace.log || status=$$?; \
	python3 compare.py $(BUILD)/compare.html $(XLEN)=$(BUILD)/trace.log || exit 1; \
	exit $$status
	HDL_TRACE=1 $(BUILD)/timing/Vrv32ima --wait-and-forward >> $(BUILD)/trace.log
	python3 report.py $(BUILD) $(XLEN) < $(BUILD)/trace.log
	grep '^PASS' $(BUILD)/trace.log
