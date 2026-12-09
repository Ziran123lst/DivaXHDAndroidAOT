# DIVA X HLE 模块本机验证构建
# 编译 hle_wire.cpp + 各 hle_*_divax.cpp + 单元测试，不依赖 FEX/shadPS4
CXX ?= g++
CXXFLAGS ?= -std=c++20 -Wall -Wextra -O2 -pthread

REF = ../../../divaft-aot/divaft-port/runtime
INC = $(addprefix -I,$(REF)/include include)
WIRE = $(REF)/hle_wire.cpp
CONTRACT = ../../data/contract_divax.tsv

.PHONY: all test posix rtc paduserservice videoout trap fios allmods clean

all: test

test: posix rtc paduserservice videoout trap fios allmods

posix: test_hle_posix_divax
	./test_hle_posix_divax $(CONTRACT)

rtc: test_hle_rtc_sysmodule
	./test_hle_rtc_sysmodule $(CONTRACT)

paduserservice: test_hle_pad_userservice
	./test_hle_pad_userservice $(CONTRACT)

videoout: test_hle_videoout_system
	./test_hle_videoout_system $(CONTRACT)

trap: test_hle_host_trap
	./test_hle_host_trap $(CONTRACT)

fios: test_hle_fios
	./test_hle_fios $(CONTRACT)

allmods: test_hle_all
	./test_hle_all $(CONTRACT)

test_hle_posix_divax: test_hle_posix_divax.cpp hle_posix_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

test_hle_rtc_sysmodule: test_hle_rtc_sysmodule.cpp hle_rtc_sysmodule_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

test_hle_pad_userservice: test_hle_pad_userservice.cpp hle_pad_userservice_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

test_hle_videoout_system: test_hle_videoout_system.cpp hle_videoout_system_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

test_hle_host_trap: test_hle_host_trap.cpp divax_host_trap.cpp hle_videoout_system_divax.cpp hle_pad_userservice_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

test_hle_fios: test_hle_fios.cpp hle_fios_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

test_hle_all: test_hle_all.cpp hle_divax_all.cpp hle_posix_divax.cpp hle_rtc_sysmodule_divax.cpp hle_pad_userservice_divax.cpp hle_videoout_system_divax.cpp hle_fios_divax.cpp $(WIRE)
	$(CXX) $(CXXFLAGS) $(INC) $^ -o $@

clean:
	rm -f test_hle_posix_divax test_hle_rtc_sysmodule test_hle_pad_userservice test_hle_videoout_system test_hle_host_trap test_hle_fios test_hle_all
