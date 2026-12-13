# SOCGuard build. Source qnxsdp-env.bat / qnxsdp-env.sh first so qcc is on PATH.
#   make            -> QNX 8.0 x86_64 binaries in bin/
#   make ARCH=aarch64le   -> for a Raspberry Pi target
#   make hosttest   -> run the C-vs-PyTorch self-test on the host (gcc)

ARCH    ?= x86_64
CC      := qcc -Vgcc_nto$(ARCH)
CFLAGS  := -O2 -std=gnu11 -Wall -Wextra -Iinclude
LDLIBS  := -lm -lsocket

BIN := bin/bms_sensor bin/bms_supervisor bin/soc_gru bin/soc_ekf bin/bms_load

all: $(BIN)

bin:
	mkdir -p bin

bin/bms_sensor: src/bms_sensor.c | bin
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

bin/bms_supervisor: src/bms_supervisor.c | bin
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

bin/soc_gru: src/soc_gru.c src/gru.c src/worker_common.c model/gru_weights.h | bin
	$(CC) $(CFLAGS) -o $@ src/soc_gru.c src/gru.c src/worker_common.c $(LDLIBS)

bin/soc_ekf: src/soc_ekf.c src/ekf.c src/worker_common.c | bin
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

bin/bms_load: src/bms_load.c | bin
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

hosttest:
	gcc -O2 -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -o bin/host_selftest \
	    test/host_selftest.c src/gru.c src/ekf.c -lm
	./bin/host_selftest data/cell_demo.csv

clean:
	rm -rf bin

.PHONY: all clean hosttest
