/* rlottie on ColibriOS is built -fno-exceptions, but libstdc++'s headers
 * still call these. The library's own versions live in functexcept.o, which
 * drags in every exception class (regex, future, ios, system_error) and
 * about half a megabyte with them. None of them is reachable from a parse
 * or a render that works, so a failure is the end of the process either way. */
#include <bits/functexcept.h>
#include <cstdlib>

namespace std {
void __throw_bad_exception() { abort(); }
void __throw_bad_alloc() { abort(); }
void __throw_bad_cast() { abort(); }
void __throw_bad_typeid() { abort(); }
void __throw_logic_error(const char *) { abort(); }
void __throw_domain_error(const char *) { abort(); }
void __throw_invalid_argument(const char *) { abort(); }
void __throw_length_error(const char *) { abort(); }
void __throw_out_of_range(const char *) { abort(); }
void __throw_out_of_range_fmt(const char *, ...) { abort(); }
void __throw_runtime_error(const char *) { abort(); }
void __throw_range_error(const char *) { abort(); }
void __throw_overflow_error(const char *) { abort(); }
void __throw_underflow_error(const char *) { abort(); }
void __throw_ios_failure(const char *) { abort(); }
void __throw_system_error(int) { abort(); }
void __throw_future_error(int) { abort(); }
void __throw_bad_function_call() { abort(); }
}
