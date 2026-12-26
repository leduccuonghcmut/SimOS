INC = -Iinclude
LIB = -lpthread

SRC = src
OBJ = obj
TEST_DIR = tests
INCLUDE = include

CC ?= gcc
DEBUG = -g
WARN = -Wall -Wextra -Werror
CFLAGS = $(WARN) $(DEBUG) -c
LFLAGS = $(WARN) $(DEBUG)

ASAN_FLAGS = -fsanitize=address,undefined -fno-omit-frame-pointer
TSAN_FLAGS = -fsanitize=thread -fno-omit-frame-pointer

vpath %.c $(SRC)
vpath %.h $(INCLUDE)

OS_SRC = cpu.c mem.c loader.c queue.c os.c sched.c timer.c mm-vm.c mm.c mm-memphy.c
OS_OBJ = $(addprefix $(OBJ)/, $(OS_SRC:.c=.o))
CORE_SRC = cpu.c mem.c loader.c queue.c sched.c timer.c mm-vm.c mm.c mm-memphy.c
HEADER = $(wildcard $(INCLUDE)/*.h)

.PHONY: all os test asan tsan clean

all: os

os: $(OS_OBJ)
	$(CC) $(INC) $(LFLAGS) $(OS_OBJ) -o os $(LIB)

$(OBJ)/%.o: %.c $(HEADER) | $(OBJ)
	$(CC) $(INC) $(CFLAGS) $< -o $@

$(OBJ):
	mkdir -p $(OBJ)

# Unit & integration test suite
test: $(addprefix $(SRC)/, $(CORE_SRC)) $(TEST_DIR)/test_phase1.c $(HEADER)
	$(CC) $(INC) $(LFLAGS) $(TEST_DIR)/test_phase1.c $(addprefix $(SRC)/, $(CORE_SRC)) -o test_phase1 $(LIB)
	./test_phase1

# Build & test under AddressSanitizer + UndefinedBehaviorSanitizer
asan: $(addprefix $(SRC)/, $(OS_SRC)) $(TEST_DIR)/test_phase1.c $(HEADER)
	$(CC) $(INC) $(LFLAGS) $(ASAN_FLAGS) $(addprefix $(SRC)/, $(OS_SRC)) -o os_asan $(LIB)
	$(CC) $(INC) $(LFLAGS) $(ASAN_FLAGS) $(TEST_DIR)/test_phase1.c $(addprefix $(SRC)/, $(CORE_SRC)) -o test_phase1_asan $(LIB)
	./test_phase1_asan

# Build & test under ThreadSanitizer
tsan: $(addprefix $(SRC)/, $(OS_SRC)) $(TEST_DIR)/test_phase1.c $(HEADER)
	$(CC) $(INC) $(LFLAGS) $(TSAN_FLAGS) $(addprefix $(SRC)/, $(OS_SRC)) -o os_tsan $(LIB)
	$(CC) $(INC) $(LFLAGS) $(TSAN_FLAGS) $(TEST_DIR)/test_phase1.c $(addprefix $(SRC)/, $(CORE_SRC)) -o test_phase1_tsan $(LIB)
	./test_phase1_tsan

clean:
	rm -rf $(OBJ) os os_asan os_tsan test_phase1 test_phase1_asan test_phase1_tsan sched mem
