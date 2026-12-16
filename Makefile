CC ?= cc
CFLAGS ?= -O2
PYTHON ?= python3

.PHONY: all check measure figures clean

all: scheduler scheduler-broken

scheduler: src/scheduler.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -pthread $(LDFLAGS) -o $@ $< $(LDLIBS)

scheduler-broken: src/scheduler.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -pthread -DBROKEN_MLFQ $(LDFLAGS) -o $@ $< $(LDLIBS)

check: all
	sh tests/check.sh

measure: check
	$(PYTHON) bench/run.py --compiler "$(CC)"

figures:
	$(PYTHON) bench/plot.py
	$(PYTHON) bench/paper_data.py

clean:
	rm -f scheduler scheduler-broken
