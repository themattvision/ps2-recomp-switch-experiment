.PHONY: all check test test-input test-audio test-disc test-install check-mini mini
.NOTPARALLEL:

all:
	python3 build.py

check:
	python3 build.py --check

check-mini:
	python3 -B build.py --mini --check

mini:
	python3 -B build.py --mini

.PHONY: gpu-probe replay replay-bin replay-pages-bin test-scene-tiles test-world
test-world:
	python3 -B -m unittest discover -s tests -p world_test.py
	@set -e; ulimit -c 0; exe=$$(mktemp "$${TMPDIR:-.}/check-world.XXXXXX"); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O1 -std=c++20 -Wl,-dead_strip -I../runtime/include tests/world_live.cpp -o "$$exe"; "$$exe"

replay-pages-bin: REPLAY_FLAGS=-DPS2_TEST_NX_PAGES
test-scene-tiles:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-tiles.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O2 -std=c++20 tests/scene_tiles.cpp -o "$$exe"; "$$exe"

replay-bin replay-pages-bin:
	@test -n "$(REPLAY_BIN)"
	$(CXX) -O3 -std=c++20 -I../runtime/include -DPS2_TEST_NX_RASTER -DPS2_TEST_NX_MEMO \
	$(REPLAY_FLAGS) -Wl,-dead_strip tests/gs_replay.cpp -o "$(REPLAY_BIN)"

replay:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-replay.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(MAKE) replay-bin REPLAY_BIN="$$exe"; "$$exe" "$(SCENE)"

gpu-probe:
	python3 -B compile_gpu.py

test: test-input test-audio test-install test-raster test-cache test-scanout test-mini-room test-core-timing test-pal test-vu-arm test-scene-tiles test-world

.PHONY: test-vu-arm
test-vu-arm:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-vu-arm.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O2 -ffp-contract=off -std=c++20 -I../runtime/include tests/vu_arm.cpp -o "$$exe"; "$$exe"

.PHONY: test-core-timing test-pal
test-core-timing:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-timing.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O2 -std=c++20 tests/core_timing.cpp -o "$$exe"; "$$exe"

test-pal:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-pal.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O3 -std=c++20 -I../runtime/include -DPS2_TEST_NX_RASTER -DPS2_TEST_NX_MEMO \
	-DPS2_TEST_NX_PAL -Wl,-dead_strip tests/pal_test.cpp -o "$$exe"; "$$exe"

.PHONY: test-mini-room
test-mini-room:
	python3 -B -m unittest discover -s tests -p mini_room_test.py

.PHONY: test-cache
test-cache:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-cache.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O3 -std=c++20 -I../runtime/include -DPS2_TEST_NX_RASTER -DPS2_TEST_NX_MEMO \
	-Wl,-dead_strip tests/cache_motion.cpp -o "$$exe"; "$$exe"

.PHONY: test-scanout
test-scanout:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-scanout.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -O2 -std=c++20 -D__SWITCH__ -I../runtime/include -Wl,-dead_strip tests/scanout_test.cpp -o "$$exe"; \
	"$$exe"

.PHONY: test-raster
test-raster:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-raster.XXXXXX); trap 'rm -f "$$exe" "$$exe.o"' EXIT; \
	$(CXX) -O2 -std=c++20 -I../runtime/include -Draster=reference -c ../runtime/src/gs/raster.cpp -o "$$exe.o"; \
	$(CXX) -O2 -std=c++20 -I../runtime/include -DPS2_TEST_NX_RASTER -DPS2_TEST_NX_MEMO -Wl,-dead_strip \
	tests/raster_test.cpp ../runtime/src/gs/raster.cpp "$$exe.o" -o "$$exe"; \
	"$$exe"

test-install:
	python3 -B -m unittest discover -s tests -p install_test.py

test-disc:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-disc.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -std=c++20 -I../runtime/include -Wl,-dead_strip tests/disc_test.cpp \
	../runtime/src/disc.cpp ../runtime/src/disc_bundle.cpp ../runtime/src/disc_folder.cpp \
	../runtime/src/inflate.cpp ../runtime/src/os.cpp -o "$$exe"; \
	"$$exe" ../../sd/switch/FuoriTutti

test-input:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-input.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -std=c++20 -D__SWITCH__ -Itests -I../runtime/include -Wl,-dead_strip \
	tests/input_test.cpp input.cpp ../runtime/src/sims_largo.cpp ../runtime/src/sims_tocco.cpp ../runtime/src/os.cpp -o "$$exe"; \
	"$$exe"

test-audio:
	@set -e; ulimit -c 0; exe=$$(mktemp ./tests/check-audio.XXXXXX); trap 'rm -f "$$exe"' EXIT; \
	$(CXX) -std=c++20 -D__SWITCH__ -Itests/audio -I../runtime/include \
	tests/audio_test.cpp audio.cpp -o "$$exe"; \
	"$$exe"
