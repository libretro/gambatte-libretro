#ifndef HB_NETPACKET_WAIT_H
#define HB_NETPACKET_WAIT_H

/* Host-side waits only; neither mode changes the virtual GB clock, the
 * netpacket protocol, or the timeout policy. The default retains Guiver's
 * platform-specific short-wait optimizations. */
#include <time.h>

#if defined(__linux__)
#include <sys/prctl.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace hb_netpacket_wait {
inline unsigned long now_ms()
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (unsigned long)ts.tv_sec * 1000UL + (unsigned long)(ts.tv_nsec / 1000000L);
}

/* The returned backend name is intended for optional session diagnostics.
 * Standard bypasses all platform-specific calls, including timer creation
 * and PR_GET_TIMERSLACK. The OS may still use its own timer policies. */
inline const char *sleep_us(long us, bool optimized)
{
   if (us <= 0) return "no-wait";
#ifdef _WIN32
   if (optimized)
   {
      /* Resolve the API dynamically for older Windows compatibility. */
      struct HighResolutionTimer
      {
         HANDLE handle;

         HighResolutionTimer() : handle(NULL)
         {
            typedef HANDLE (WINAPI *CreateTimerFn)(
               LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
            HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
            CreateTimerFn create = kernel
               ? reinterpret_cast<CreateTimerFn>(
                    GetProcAddress(kernel, "CreateWaitableTimerExW"))
               : NULL;
            if (create)
               handle = create(NULL, NULL,
                  CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                  TIMER_MODIFY_STATE | SYNCHRONIZE);
         }
         ~HighResolutionTimer()
         {
            if (handle) CloseHandle(handle);
         }
      };
      static HighResolutionTimer timer;
      if (timer.handle)
      {
         LARGE_INTEGER due;
         due.QuadPart = -static_cast<LONGLONG>(us) * 10;
         if (SetWaitableTimer(timer.handle, &due, 0, NULL, NULL, FALSE)
               && WaitForSingleObject(timer.handle, INFINITE) == WAIT_OBJECT_0)
            return "windows-high-resolution";
      }
   }
#endif
   struct timespec ts;
   ts.tv_sec = us / 1000000L;
   ts.tv_nsec = (us % 1000000L) * 1000L;
#if defined(__linux__) && defined(PR_GET_TIMERSLACK) && defined(PR_SET_TIMERSLACK)
   if (optimized)
   {
      /* Reduce timer coalescing for this wait only. A missing or denied
       * prctl operation is not fatal: nanosleep remains available. */
      const int old_slack = prctl(PR_GET_TIMERSLACK, 0UL, 0UL, 0UL, 0UL);
      const bool changed = old_slack > 1 &&
         prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL) == 0;
      nanosleep(&ts, NULL);
      if (changed && prctl(PR_SET_TIMERSLACK,
            static_cast<unsigned long>(old_slack), 0UL, 0UL, 0UL) != 0)
         return "linux-timerslack-restore-failed";
      if (changed || old_slack == 1) return "linux-minimal-timerslack";
      return "nanosleep-fallback";
   }
#endif
   nanosleep(&ts, NULL);
   return optimized ? "nanosleep-fallback" : "nanosleep-standard";
}

/* Preserve the original optimized helper signature for other netplay
 * accessories sharing it. A selectable owner calls the two-argument form. */
inline void sleep_us(long us) { (void)sleep_us(us, true); }
} // namespace hb_netpacket_wait

#endif
