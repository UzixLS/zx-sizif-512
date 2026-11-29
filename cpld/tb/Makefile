export PATH := /opt/modelsim201/modelsim_ase/bin:${PATH}
export PATH := /cygdrive/c/Hwdev/modelsim201/modelsim_ase/win32aloem:${PATH}
export PATH := /cygdrive/c/Hwdev/iverilog/bin/:${PATH}
export PATH := /cygdrive/c/Hwdev/sjasmplus/:${PATH}
export PATH := /cygdrive/c/Dev/srec/bin/:${PATH}
export PATH := /c/Hwdev/modelsim201/modelsim_ase/win32aloem:${PATH}
export PATH := /c/Hwdev/iverilog/bin/:${PATH}
export PATH := /c/Hwdev/sjasmplus/:${PATH}
export PATH := /c/Dev/srec/bin/:${PATH}

CPU_RTL := $(wildcard ../vendor/z80-silicon-rtl/rtl/*.v)

all: testbench_zx_ula

testbench_zx_ula: IVFLAGS+=-I../rtl/
testbench_zx_ula: VLOGFLAGS+=+incdir+../rtl +define+REV_D +define+TESTBENCH
testbench_zx_ula: VSIMFLAGS+=+nowarn3722 +nowarn8822 +nowarn3017 +nowarn3155
testbench_zx_ula: testbench_zx_ula.v ../rtl/common.sv $(wildcard stubs/*.v ../rtl/*.vhd ../rtl/*.v ../rtl/*.sv)
testbench_zx_ula: $(CPU_RTL)
testbench_zx_ula: rom.mem

testbench_memcontroller: testbench_memcontroller.v

xtestbench_%:
	iverilog -g2005-sv ${IVFLAGS} -o $@.vvp $^
	vvp $@.vvp
	@rm $@.vvp

testbench_%:
	test ! -d work || rm -rf work
	vlib work
	test ! -n "$(filter %.v %.sv,$^)" || vlog -quiet -sv ${VLOGFLAGS} $(filter %.v %.sv,$^)
	test ! -n "$(filter %.vhd %.vhdl,$^)" || vcom -quiet ${VCOMFLAGS} $(filter %.vhd %.vhdl,$^)
	vsim ${VSIMFLAGS} -batch -quiet -do 'run -all' $@
	test ! -r transcript || rm transcript

%.bin: %.asm
	sjasmplus $<

%.mem: %.bin
	srec_cat $< -binary -o $@ -vmem 8

clean:
	rm -rf ivl_vhdl_work/ work/ *.bin *.mem *.vcd

-include Makefile.local
