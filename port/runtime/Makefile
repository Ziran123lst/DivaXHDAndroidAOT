# DIVA X HLE 模块本机验证构建
# 把全部 hle_*_divax.cpp 编成静态库，再逐个链接单元测试；不依赖 FEX/shadPS4。
CXX ?= g++
CXXFLAGS ?= -std=c++20 -Wall -Wextra -Werror -O2 -pthread
AR ?= ar

REF = ../../../divaft-aot/divaft-port/runtime
INC = -I$(REF)/include -Iinclude
CONTRACT = ../../data/contract_divax.tsv
OBJDIR = build
LIB = $(OBJDIR)/libdivaxhle.a

MODULES = \
	hle_posix_divax.cpp \
	hle_rtc_sysmodule_divax.cpp \
	hle_pad_userservice_divax.cpp \
	hle_videoout_system_divax.cpp \
	hle_fios_divax.cpp \
	hle_kernel_divax.cpp \
	hle_libc_divax.cpp \
	hle_gnm_divax.cpp \
	hle_storage_divax.cpp \
	hle_np_divax.cpp \
	hle_audio_divax.cpp \
	hle_codec_divax.cpp \
	hle_ui_divax.cpp \
	hle_vr_divax.cpp \
	hle_unknown_divax.cpp \
	hle_eboot_gap_divax.cpp \
	hle_stub.cpp \
	divax_guest_call.cpp \
	divax_pm4.cpp \
	divax_pm4_emit.cpp \
	divax_gfx_ir.cpp \
	divax_vulkan_cmd.cpp \
	divax_loader.cpp \
	divax_bootstrap.cpp \
	divax_guest_runtime.cpp \
	hle_divax_all.cpp

OBJS = $(addprefix $(OBJDIR)/,$(MODULES:.cpp=.o)) \
	$(OBJDIR)/divax_host_trap.o $(OBJDIR)/hle_wire.o

TESTS = test_hle_posix_divax test_hle_rtc_sysmodule test_hle_pad_userservice \
	test_hle_videoout_system test_hle_host_trap test_hle_fios test_hle_kernel \
	test_hle_libc test_hle_gnm test_hle_platform test_hle_all test_hle_coverage \
	test_hle_eboot_gap test_divax_pm4 test_divax_bootstrap test_divax_loader \
	test_divax_guest_runtime test_divax_gfx_translate test_divax_end_to_end \
	test_divax_gnm_pm4

.PHONY: all test clean

all: test

test: $(TESTS)
	@for t in $(TESTS); do echo "=== $$t ==="; ./$$t $(CONTRACT) || exit 1; done

$(LIB): $(OBJS)
	@mkdir -p $(OBJDIR)
	$(AR) rcs $@ $^

$(OBJDIR)/%.o: %.cpp
	@mkdir -p $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(INC) -c $< -o $@

$(OBJDIR)/hle_wire.o: $(REF)/hle_wire.cpp
	@mkdir -p $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(INC) -c $< -o $@

test_hle_%: test_hle_%.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_gnm_pm4: test_divax_gnm_pm4.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_pm4: test_divax_pm4.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_bootstrap: test_divax_bootstrap.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_loader: test_divax_loader.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_guest_runtime: test_divax_guest_runtime.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_gfx_translate: test_divax_gfx_translate.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

test_divax_end_to_end: test_divax_end_to_end.cpp $(LIB)
	$(CXX) $(CXXFLAGS) $(INC) $< $(LIB) -o $@

clean:
	rm -rf $(OBJDIR) $(TESTS)
