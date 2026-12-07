# Makefile - convenience targets (the README also lists the plain gcc commands).
#
#   make            build baseline and optimized at -O2 into build/
#   make levels     build both programs at -O0, -O2 and -O3 into build/
#   make test       run the edge-case and correctness tests
#   make bench      run the multi-size benchmark (results/benchmark_thr30000.csv)
#   make opt-levels run the -O0 / -O2 / -O3 comparison (results/opt_levels.csv)
#   make plots      draw the charts in results/ (needs python3 + matplotlib)
#   make clean      remove build/ (keeps data/ and results/)
CC     ?= gcc
CFLAGS ?= -Wall -Wextra

.PHONY: all levels test bench opt-levels plots clean

all: build/baseline build/optimized build/gen_data

build:
	mkdir -p build

build/%: %.c case_csv.h | build
	$(CC) $(CFLAGS) -O2 $< -o $@

levels: | build
	for lvl in O0 O2 O3; do \
	  $(CC) $(CFLAGS) -$$lvl baseline.c  -o build/baseline_$$lvl; \
	  $(CC) $(CFLAGS) -$$lvl optimized.c -o build/optimized_$$lvl; \
	done

test:
	./tests/run_tests.sh

bench:
	./run_bench.sh

opt-levels:
	./run_levels.sh

plots:
	python3 plot_results.py

clean:
	rm -rf build
