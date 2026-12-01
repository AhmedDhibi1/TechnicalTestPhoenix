CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -Wall -Wextra -I../include
LDLIBS  := -ljson-c

OBJS := phoenixctl.o phx_user.o fsm.o

all: phoenixctl

phoenixctl: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

%.o: %.c phx_user.h fsm.h ../include/phoenix_mon.h
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f phoenixctl $(OBJS)

.PHONY: all clean
