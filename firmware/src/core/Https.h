#pragma once

// HTTPS from the board: the mbedTLS allocator pointed at PSRAM for the length of a request.
//
// The precompiled mbedTLS allocates from internal RAM only, and a handshake needs more than the ~48 KB the radio and the
// pages leave free (the request failed with -1 there). While a TlsPsram object lives, its allocator is PSRAM (internal
// as the fallback); when the last one goes, the stock one is put back, so the internal heap is not touched and nothing
// else stutters. Several tasks may hold one at the same time (update check, weather station): a count decides.
// Hold it for the whole request: the TLS client must be destroyed before it is.

#include <Arduino.h>
#include <esp_heap_caps.h>

extern "C" {
int mbedtls_platform_set_calloc_free(void *(*calloc_func)(size_t, size_t), void (*free_func)(void *));
}

// A TLS handshake wants most of the internal RAM that is left (about 47 KB idle); below it, wait.
constexpr uint32_t HTTPS_MIN_FREE_HEAP = 38000;

class TlsPsram {
 public:
  TlsPsram()
  {
    portENTER_CRITICAL(&mux());
    if (count()++ == 0) mbedtls_platform_set_calloc_free(psramCalloc, release);
    portEXIT_CRITICAL(&mux());
  }
  ~TlsPsram()
  {
    portENTER_CRITICAL(&mux());
    if (--count() == 0) mbedtls_platform_set_calloc_free(internalCalloc, release);  // the stock setting (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC)
    portEXIT_CRITICAL(&mux());
  }
  TlsPsram(const TlsPsram &) = delete;
  TlsPsram &operator=(const TlsPsram &) = delete;

 private:
  static portMUX_TYPE &mux() { static portMUX_TYPE m = portMUX_INITIALIZER_UNLOCKED; return m; }
  static int &count() { static int n = 0; return n; }
  static void *psramCalloc(size_t n, size_t size)
  {
    void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  static void *internalCalloc(size_t n, size_t size) { return heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
  static void release(void *p) { heap_caps_free(p); }
};
