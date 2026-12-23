VERILATOR ?= verilator
CC ?= cc
BUILD := $(abspath ../build/hdl)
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
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DRISCV_XLEN=32 -DENABLE_TRACE=0 -c $< -o $@

$(BUILD)/compare/Vrv32ima: rv32ima.sv test_cpu.cpp $(CORE_OBJ) Makefile
	mkdir -p $(BUILD)/compare
	$(VERILATOR) --cc --exe --build --top-module rv32ima "-GDATA_LIMIT=33'd256" "-GFORWARD=1'b1" "-GWB_BYPASS=1'b1" --Mdir $(BUILD)/compare \
		-CFLAGS "-std=c++17 -DRISCV_XLEN=32 -I$(abspath $(CORE))" \
		-LDFLAGS "$(CORE_OBJ)" $(abspath rv32ima.sv test_cpu.cpp)

$(BUILD)/timing/Vrv32ima: rv32ima.sv test_cpu.cpp $(CORE_OBJ) Makefile
	mkdir -p $(BUILD)/timing
	$(VERILATOR) --cc --exe --build --top-module rv32ima "-GDATA_LIMIT=33'd256" --Mdir $(BUILD)/timing \
		"-GFORWARD=1'b1" -GMUL_CYCLES=3 -GDIV_CYCLES=32 \
		-CFLAGS "-std=c++17 -DRISCV_XLEN=32 -I$(abspath $(CORE))" \
		-LDFLAGS "$(CORE_OBJ)" $(abspath rv32ima.sv test_cpu.cpp)

.PHONY: report
report: $(BUILD)/compare/Vrv32ima $(BUILD)/timing/Vrv32ima
	HDL_TRACE=1 $< > $(BUILD)/trace.log
	HDL_TRACE=1 $(BUILD)/timing/Vrv32ima --wait-and-forward >> $(BUILD)/trace.log
	python3 report.py $(BUILD) < $(BUILD)/trace.log
	grep '^PASS' $(BUILD)/trace.log
