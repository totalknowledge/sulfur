#ifdef SULFUR_TYPED_WORKLOAD
#ifndef SULFUR_STRUCTURED_WORKLOAD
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
#endif

__attribute__((import_module("engine.tools"), import_name("portable")))
extern int host_portable(const unsigned char *map, unsigned map_size, int optional_present,
    const unsigned char *array, unsigned array_size, unsigned char *result, unsigned capacity);

int portable(int valid)
{
    const unsigned char map[] = {8, 1, 0, 0, 0, 6, 0, 0, 0, 'a', 'm', 'o', 'u', 'n', 't',
        2, 42, 0, 0, 0, 0, 0, 0, 0};
    unsigned char returned[sizeof(map)];
    const unsigned char *input = valid ? map : (const unsigned char *)0xfffffffeU;
    const int size = host_portable(input, sizeof(map), 0, 0, 0, returned, sizeof(returned));
    return size == sizeof(map) && returned[0] == 8 && returned[16] == 42 ? returned[16] : -1;
}

#ifdef SULFUR_STRUCTURED_WORKLOAD
static unsigned char arguments[8192];
static unsigned char result[8192];
static const unsigned char callback[] = {12, 18, 0, 0, 0,
    's', 't', 'r', 'u', 'c', 't', 'u', 'r', 'e', 'd', 'C', 'a', 'l', 'l', 'b', 'a', 'c', 'k'};

static unsigned long long span(const unsigned char *bytes, unsigned size)
{
    return ((unsigned long long)size << 32) | (unsigned)bytes;
}

const struct {
    unsigned char *data;
    unsigned size;
} structured_scratch __asm__("__sulfur_embed_scratch_v1") = {arguments, sizeof(arguments)};

static unsigned long long round_trip_map(const unsigned char *input, unsigned size)
{
    if (size == 0 || input[0] != 8) {
        return 0;
    }
    const int written = host_portable(input, size, 0, 0, 0, result, sizeof(result));
    return written > 0 ? span(result, (unsigned)written) : 0;
}

__attribute__((export_name("__sulfur_embed_v1_roundTrip")))
unsigned long long round_trip(const unsigned char *input, unsigned size)
{
    if (size < 5 || input[0] != 7 || input[1] != 1) {
        return 0;
    }
    return round_trip_map(input + 5, size - 5);
}

__attribute__((export_name("__sulfur_embed_v1_structuredCallback")))
unsigned long long structured_callback(const unsigned char *input, unsigned size)
{
    return round_trip(input, size);
}

__attribute__((export_name("__sulfur_embed_v1_makeStructuredCallback")))
unsigned long long make_structured_callback(const unsigned char *input, unsigned size)
{
    return size == 5 && input[0] == 7 && input[1] == 0 ? span(callback, sizeof(callback)) : 0;
}

__attribute__((export_name("__sulfur_embed_v1_callWithCallback")))
unsigned long long call_with_callback(const unsigned char *input, unsigned size)
{
    if (size < 5 + sizeof(callback) || input[0] != 7 || input[1] != 2) {
        return 0;
    }
    for (unsigned i = 0; i < sizeof(callback); ++i) {
        if (input[5 + i] != callback[i]) {
            return 0;
        }
    }
    return round_trip_map(input + 5 + sizeof(callback), size - 5 - sizeof(callback));
}

__attribute__((export_name("__sulfur_embed_v1_invalidResult")))
unsigned long long invalid_result(const unsigned char *input, unsigned size)
{
    (void)input;
    (void)size;
    return (4ULL << 32) | 0xfffffffeU;
}
#endif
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

unsigned count(unsigned iterations)
{
    unsigned completed = 0;
    while (completed < iterations) {
        ++completed;
        __asm__ volatile("" : "+r"(completed));
    }
    return completed;
}

void spin(void)
{
    for (;;) {
        __asm__ volatile("" ::: "memory");
    }
}
#endif
