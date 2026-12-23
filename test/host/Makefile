# mount_firmware — host test harness.
#
#   make build     compile the production C (mount + motors direct functions +
#                  generator) into a shared library with RTOS/timer/time mocked
#   make test      run the host test suite (Python unittest)

CC      ?= cc
PYTHON  ?= python3
HOSTDIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT    := $(HOSTDIR)../..

# Mount profile — H300 (default), bft or monturita.  This is the same
# selector the Python harness reads (NRM_TEST_PROFILE).
NRM_TEST_PROFILE ?= H300

STUB_INC := -I$(HOSTDIR)stubs -I$(HOSTDIR)
PROD_INC := -I$(ROOT)/main \
            -I$(ROOT)/main/motors -I$(ROOT)/main/tmc \
            -I$(ROOT)/main/stepcheck \
            -I$(ROOT)/main/profiles

CFLAGS := -shared -fPIC -std=c11 -O2 -Wall -Wextra -DHOST_TEST $(STUB_INC) $(PROD_INC)

MOTOR_SRCS := \
  motors_current_state.c motors_enter_error_state.c \
  motors_stop.c motors_control.c motors_park.c motors_unpark.c \
  motors_limits.c motors_reference.c \
  motors_curve.c motors_step_generator.c motors_step_generator_hw.c \
  motors_emitted_pulses.c \
  motors_motion_task.c \
  motors_microsteps.c  motors_capabilities.c motors_power.c

STEPCHECK_SRCS := \
  stepcheck_init.c stepcheck_pcnt.c stepcheck_expect.c \
  stepcheck_tick.c stepcheck_sample.c

PROD_SRCS := $(addprefix $(ROOT)/main/motors/,$(MOTOR_SRCS)) \
             $(addprefix $(ROOT)/main/stepcheck/,$(STEPCHECK_SRCS)) \
             $(ROOT)/main/motors/motors_axis_units.c \
             $(ROOT)/main/profiles/profile_$(NRM_TEST_PROFILE).c

HOST_SRCS := $(HOSTDIR)host_main.c $(HOSTDIR)host_rtos.c $(HOSTDIR)host_gptimer.c \
             $(HOSTDIR)host_gpio.c $(HOSTDIR)host_pcnt.c $(HOSTDIR)host_time.c \
             $(HOSTDIR)tmc_stubs.c

# One library per profile, so `make NRM_TEST_PROFILE=bft test` never reuses the H300 build.
LIB := $(HOSTDIR)libhost_$(NRM_TEST_PROFILE).so

.PHONY: build test test-all clean

build: $(LIB)

$(LIB): $(PROD_SRCS) $(HOST_SRCS) $(HOSTDIR)host_internal.h
	$(CC) $(CFLAGS) $(PROD_SRCS) $(HOST_SRCS) -lpthread -lm -o $(LIB)

test: build
	NRM_TEST_PROFILE=$(NRM_TEST_PROFILE) PYTHONDONTWRITEBYTECODE=1 $(PYTHON) -m unittest discover -s $(HOSTDIR) -v

# Run all profiles.  Each runs the full host suite: the common motion suite
# (stop barrier, generator, tracking, move-axis, slew ramp) plus the
# per-profile geometry tests, all against the selected profile's scale/polarity.
test-all:
	$(MAKE) NRM_TEST_PROFILE=H300 clean test
	$(MAKE) NRM_TEST_PROFILE=bft clean test
	$(MAKE) NRM_TEST_PROFILE=monturita clean test

clean:
	rm -f $(HOSTDIR)/libhost_*.so
