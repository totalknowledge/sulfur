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
