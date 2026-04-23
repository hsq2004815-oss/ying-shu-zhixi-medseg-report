# Edge maintain project Makefile

CROSS_COMPILE =

CC = $(CROSS_COMPILE)gcc
LD = $(CROSS_COMPILE)ld

INC = -I ../libgoahead/inc \
	  -I ./src
LIB = -L ./lib \
	  -lgo

CFLAGS = $(INC) -fPIC -fstack-protector --param=ssp-buffer-size=4 -Wformat -Wformat-security \
	-Wl,-z,relro,-z,now -Wl,--as-needed -Wl,--no-copy-dt-needed-entries -Wl,-z,noexecstatck -Wl,-z,noexecheap -w -g \
	-D_REENTRANT -DPIC -DME_COM_COMPILER=1 -DME_COM_LIB=1 -DME_COM_MATRIXSSL=0 -DME_COM_MBEDTLS=1 \
	-DME_COM_NANOSSL=0 -DME_COM_OPENSSL=0 -DME_COM_OSDEP=1 -DME_COM_SSL=1 -DME_COM_VXWORKS=0 \
	-DME_DEBUG -D_FILE_OFFSET_BITS=64 -DMBEDTLS_USER_CONFIG_FILE=\"embedtls.h\"

LDFLAGS = $(LIB) -Wl,-rpath,'$$ORIGIN/lib' -lpthread -lrt -lm -ldl
CSRC = $(wildcard ./src/*.c)
COBJS = $(patsubst %.c, %.o, $(CSRC))

TARGET = edge-maintain-goahead

all: $(TARGET)

$(TARGET): $(COBJS)
	$(CC) -Wl,--gc-sections -o $@ -Wl,--start-group $(COBJS) $(LDFLAGS) -Wl,--end-group

$(COBJS):%.o:%.c
	$(CC) -c $(CFLAGS) -o $@ $<

.PHONY: clean distclean

clean:
	-rm -f $(COBJS)

distclean: clean
	-rm -f $(TARGET) $(COBJS)
