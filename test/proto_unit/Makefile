# PROTO01 protocol unit tests — pure CSV framing/parsing/serialization, plus
# dispatch/handshake/idempotency over the real proto layer with stubbed
# mount/motors and ESP.
#
#   make test   compile with the host C compiler and run both suites (no ESP-IDF,
#               no hardware).

CC      ?= cc
ROOT    := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))../..
PROTO   := $(ROOT)/main/proto
STUBS   := stubs

CFLAGS  := -std=c11 -O2 -Wall -Wextra \
           -I$(STUBS) -I$(ROOT)/main -I$(PROTO) \
           -I$(ROOT)/main/mount -I$(ROOT)/main/motors -I$(ROOT)/main/profiles \
           -I$(ROOT)/main/geometry -I$(ROOT)/main/motion

# Pure core (framing + parse + serialize + result mapping).
PURE_SRCS := $(PROTO)/proto_line.c $(PROTO)/proto_csv.c

# Dispatch/handlers/session/frame, linked against the mount/motors + ESP stubs.
DISPATCH_SRCS := $(PURE_SRCS) \
                 $(PROTO)/proto_session.c $(PROTO)/proto_dispatch.c \
                 $(PROTO)/proto_frame.c \
                 $(PROTO)/proto_capabilities.c $(PROTO)/proto_state.c \
                 $(PROTO)/proto_config.c $(PROTO)/proto_control.c \
                 $(PROTO)/proto_action.c $(PROTO)/proto_query.c \
                 stubs.c

.PHONY: test clean

test: test_proto test_dispatch
	./test_proto
	./test_dispatch

test_proto: test_proto.c $(PURE_SRCS) $(PROTO)/proto_line.h $(PROTO)/proto_csv.h
	$(CC) $(CFLAGS) test_proto.c $(PURE_SRCS) -lm -o $@

test_dispatch: test_dispatch.c $(DISPATCH_SRCS) $(PROTO)/proto_internal.h
	$(CC) $(CFLAGS) test_dispatch.c $(DISPATCH_SRCS) -lm -o $@

clean:
	rm -f test_proto test_dispatch
