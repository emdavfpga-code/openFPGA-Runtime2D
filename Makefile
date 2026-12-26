CC = gcc
CFLAGS = -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -Wno-missing-field-initializers -Wno-override-init -MMD -MP
SRC = $(wildcard src/*.c)
all: build/gmrun build/gmrun32 build/gmrun-check
define VARIANT
build/$(1): $(patsubst src/%.c,build/$(1).o/%.o,$(SRC))
	$$(CC) $(2) -o $$@ $$^ -lm
build/$(1).o/%.o: src/%.c
	@mkdir -p $$(@D)
	$$(CC) $$(CFLAGS) $(2) -c -o $$@ $$<
-include $(patsubst src/%.c,build/$(1).o/%.d,$(SRC))
endef
$(eval $(call VARIANT,gmrun,))
$(eval $(call VARIANT,gmrun32,-DGM_REAL32))
$(eval $(call VARIANT,gmrun-check,-O1 -fsanitize=address -fsanitize=undefined -fno-sanitize-recover=undefined))
test:
	sh tests/go.sh
.PHONY: all test
