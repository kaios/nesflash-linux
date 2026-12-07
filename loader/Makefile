# Rebuilds resources/loader.bin from loader.s (needs cc65: apt install cc65).
# The built binary is committed, so building nesflash does not need cc65.
CA65 ?= ca65
LD65 ?= ld65
OUT = ../resources/loader.bin

$(OUT): loader.s loader.cfg
	$(CA65) -o loader.o loader.s
	$(LD65) -C loader.cfg -o $@ loader.o
	rm -f loader.o

check: $(OUT)
	python3 ../tests/stubsim.py $(OUT)

.PHONY: check
