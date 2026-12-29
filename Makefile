CFLAGS=-O3 -std=gnu11 -Wall -Wno-unused-function -ffp-contract=off -mcpu=native $(X)
B?=build
all: $(B)/murkenc $(B)/murkdec
$(B)/%: src/%.c src/format.h src/common.h src/snow.h src/snowfit.h
	@mkdir -p $(B)
	clang $(CFLAGS) -o $@ $<
$(B)/murkenc: src/enc.c src/format.h src/common.h src/snow.h src/snowfit.h
	@mkdir -p $(B)
	clang $(CFLAGS) -o $@ src/enc.c
$(B)/murkdec: src/dec.c src/format.h src/common.h src/snow.h src/snowfit.h
	@mkdir -p $(B)
	clang $(CFLAGS) -o $@ src/dec.c
