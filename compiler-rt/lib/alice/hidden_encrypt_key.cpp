// compiler-rt/lib/hidden/hidden_runtime.cpp
#include <cstdint>
#include <iostream>

// ./bin/clang++ -isysroot $(xcrun --show-sdk-path) -std=c++23 -c ../compiler-rt/lib/alice/hidden_encrypt_key.cpp -o hidden_runtime.o
// ./bin/clang++ -isysroot $(xcrun --show-sdk-path) -std=c++23 -fpass-plugin=./lib/LowerHiddenIntrinsics.dylib unopenable_test.cpp hidden_runtime.o -o eye_unopenable

#ifdef __APPLE__
    #include <stdlib.h> // arc4random_buf
#else
    #include <stdlib.h>
    #include <sys/random.h>
#endif

// One key per thread
__thread uint64_t __hidden_field_key = 0;
__thread bool     __hidden_key_inited = false;

extern "C" {

void __hidden_init_key() {
    #ifdef __APPLE__
        arc4random_buf(&__hidden_field_key, sizeof(__hidden_field_key));
    #else
        getrandom(&__hidden_field_key, sizeof(__hidden_field_key), 0);
    #endif

    __hidden_key_inited = true;
   // if (std::getenv("DEBUG_PRINTS"))
    //    std::cout << "initialized key to: " << __hidden_field_key << "\n";
}

uint64_t __hidden_read_key() {
    if (!__hidden_key_inited)
        __hidden_init_key();
    return __hidden_field_key;
}

} // extern "C"

// Auto-init main thread before main() runs. Worker threads init lazily
// on first call to __hidden_read_key().
/*__attribute__((constructor))
static void __hidden_auto_init() {
    __hidden_init_key();
}*/

/*
Without std::cout:
  program starts
  → __hidden_runtime_init() fires (constructor)
  → calls arc4random_buf()
  → arc4random_buf() internally needs some libc state
  → libc not fully initialized yet  ← problem
  → crash / undefined behavior

With std::cout:
  program starts
  → iostream static initializers run  (Clang's __cxa_* runtime)
  → this forces full libc/libstdc++ initialization
  → __hidden_runtime_init() fires
  → arc4random_buf() works fine  ← libc already ready

  The __attribute__((constructor)) runs before main() but the ordering
  among constructors from different translation units / libraries is not guaranteed.
*/
