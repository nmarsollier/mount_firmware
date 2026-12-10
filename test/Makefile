# NRM-HA / BFT / Monturita — test suite runner
#
#   make flash         flash the firmware
#   make test-cdc      serial protocol (CDC-ACM); auto-detects the profile
#   make test-cdc NRM_TEST_PROFILE=bft   run only the BFT tests
#   make test-cdc-move-axis  continuous MoveAxis group only (all mounts)
#   make test-cdc-all  run the common + NRM-HA + BFT + Monturita suites (all mounts)
#   make test-host     host harness (production C, RTOS/RMT mocked)
#   make test-proto    PROTO01 protocol unit tests (pure CSV, no hardware)

# PORT auto-detects the board's USB-Serial/JTAG endpoint unless overridden
# (e.g. `make -C test flash PORT=/dev/cu.usbserial-XXXX`).
PORT   ?= $(shell cd proto && python3 -c "from client import detect_flash_port; print(detect_flash_port() or '')")

# CDC-ACM protocol ports.  SERIAL is the single-port default; test-cdc-all
# selects each device explicitly with SERIAL_NRM_HA / SERIAL_BFT /
# SERIAL_MONTURITA.  When left empty the pytest fixture auto-detects by USB
# VID/PID.
SERIAL ?=
SERIAL_NRM_HA ?=
SERIAL_BFT ?=
SERIAL_MONTURITA ?=

# Active mount profile (nrm_ha|bft|monturita).  Empty = auto-detect from CAPABILITIES.
NRM_TEST_PROFILE ?=

.PHONY: flash test-cdc test-cdc-move-axis test-cdc-all test-host test-proto

# Flash the firmware.
flash:
	@test -n "$(PORT)" || { echo "No USB-Serial/JTAG port found — is the board connected and in boot mode? (override with PORT=/dev/cu.usbserial-XXXX)"; exit 1; }
	cd .. && source ~/.espressif/v6.0.1/esp-idf/export.sh && idf.py -p $(PORT) flash

# Serial protocol suite (one profile, or auto-detect).
test-cdc:
	@echo "== Serial protocol (CDC-ACM) =="
	@cd proto && NRM_SERIAL=$(SERIAL) NRM_TEST_PROFILE=$(NRM_TEST_PROFILE) python3 -m pytest -v

# Continuous MoveAxis group only (auto-detect profile, or override with
# NRM_TEST_PROFILE).  Runs the same fixtures/helpers as test-cdc, scoped to
# test_move_axis_continuous.py.
test-cdc-move-axis:
	@echo "== Serial protocol — MoveAxis continuo =="
	@cd proto && NRM_SERIAL=$(SERIAL) NRM_TEST_PROFILE=$(NRM_TEST_PROFILE) python3 -m pytest -v test_move_axis_continuous.py

# Serial protocol suite for all profiles (common + per-profile tests).  Every
# device must be selected explicitly and distinctly; each identity is validated
# before its tests start.
test-cdc-all:
	@test -n "$(SERIAL_NRM_HA)" || { echo "test-cdc-all requires SERIAL_NRM_HA (e.g. SERIAL_NRM_HA=/dev/cu.usbmodemXXXX)"; exit 1; }
	@test -n "$(SERIAL_BFT)" || { echo "test-cdc-all requires SERIAL_BFT (e.g. SERIAL_BFT=/dev/cu.usbmodemYYYY)"; exit 1; }
	@test -n "$(SERIAL_MONTURITA)" || { echo "test-cdc-all requires SERIAL_MONTURITA (e.g. SERIAL_MONTURITA=/dev/cu.usbmodemZZZZ)"; exit 1; }
	@test "$(SERIAL_NRM_HA)" != "$(SERIAL_BFT)" -a "$(SERIAL_NRM_HA)" != "$(SERIAL_MONTURITA)" -a "$(SERIAL_BFT)" != "$(SERIAL_MONTURITA)" || { echo "SERIAL_NRM_HA, SERIAL_BFT and SERIAL_MONTURITA must be pairwise different ports"; exit 1; }
	@$(MAKE) test-cdc NRM_TEST_PROFILE=nrm_ha SERIAL=$(SERIAL_NRM_HA)
	@$(MAKE) test-cdc NRM_TEST_PROFILE=bft SERIAL=$(SERIAL_BFT)
	@$(MAKE) test-cdc NRM_TEST_PROFILE=monturita SERIAL=$(SERIAL_MONTURITA)

# Host harness: compiles the production mount/motors C (scheduler, queue,
# motion loop, RMT encoding) with RTOS/RMT/time mocked and runs the host suite.
# NRM_TEST_PROFILE selects the profile for both the compiled library and the
# Python harness; when unset the host Makefile falls back to nrm_ha.
test-host:
	@echo "== Host harness (production C, mocked RTOS/RMT) =="
	@$(MAKE) -C host test $(if $(NRM_TEST_PROFILE),NRM_TEST_PROFILE=$(NRM_TEST_PROFILE))

# PROTO01 protocol unit tests: pure CSV framing/parsing/serialization, plus the
# hardware-independent Python client checks.
test-proto:
	@echo "== PROTO01 protocol unit tests =="
	@$(MAKE) -C proto_unit test
	@echo "== PROTO01 Python client checks =="
	@cd proto && python3 client_checks.py
