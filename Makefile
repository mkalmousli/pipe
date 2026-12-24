CC ?= cc
TARGETS := linux release run test kit android kit-android

$(TARGETS): out/build
	@out/build $@ $(T)

out/build: $(wildcard build*.c)
	@mkdir -p out
	@$(CC) -std=gnu11 -O1 -Wall -Wextra -Wshadow -o $@ build.c

clean:
	@rm -rf out

.PHONY: $(TARGETS) clean
.DEFAULT_GOAL := linux
