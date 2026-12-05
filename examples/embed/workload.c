#ifdef SULFUR_TYPED_WORKLOAD
__attribute__((import_module("engine.tools"), import_name("convert")))
extern int host_convert(int flag, long long number, double real, const char *text, unsigned text_size,
    const unsigned char *bytes, unsigned byte_count, const char *callback, unsigned callback_size,
    unsigned char *result, unsigned capacity);

static unsigned char storage[16];

int again(void)
{
    return 73;
}

int convert(int flag)
{
    const unsigned char payload[] = {0, 255, 7};
    const int size = host_convert(flag, -4294967297LL, 1.25, "café", 5,
        payload, sizeof(payload), "again", 5, storage, sizeof(storage));
    return size == 3 && storage[0] == 7 && storage[1] == 0 && storage[2] == 255 ? size : -1;
}
#else
__attribute__((import_module("test"), import_name("double")))
extern int host_double(int number);

int add(int first, int second)
{
    return first + second;
}

int through_host(int number)
{
    return host_double(number);
}

int grow(unsigned pages)
{
    return (int)__builtin_wasm_memory_grow(0, pages);
}

void spin(void)
{
    for (;;) {
        __asm__ volatile("" ::: "memory");
    }
}
#endif
