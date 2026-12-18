/* rlottie on ColibriOS: kos32-g++ 5.4 has no gthreads, so <mutex>,
 * <condition_variable> and <future> declare next to nothing. rlottie is
 * built without LOTTIE_THREAD_SUPPORT and only ever renders synchronously,
 * so single-threaded stand-ins are enough. */
#ifndef RLOTTIE_KOS_COMPAT_H
#define RLOTTIE_KOS_COMPAT_H
#ifdef __cplusplus
/* vglobal.h includes <iostream> in every file and nothing prints; the
 * static ios_base::Init it brings drags in all of iostream and locale. */
#define _GLIBCXX_IOSTREAM 1
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <future>
#include <utility>

namespace std {
using ::lround;
using ::lroundf;

class mutex {
public:
	constexpr mutex() noexcept {}
	mutex(const mutex &) = delete;
	mutex &operator=(const mutex &) = delete;
	void lock() {}
	bool try_lock() { return true; }
	void unlock() {}
};

class condition_variable {
public:
	void notify_one() noexcept {}
	void notify_all() noexcept {}
	void wait(unique_lock<mutex> &) {}
	template <class P> void wait(unique_lock<mutex> &, P) {}
};

template <class T> struct kos_shared_state {
	T value;
	bool ready = false;
};

template <class T> class future {
public:
	future() = default;
	explicit future(shared_ptr<kos_shared_state<T>> s) : st(std::move(s)) {}
	bool valid() const noexcept { return st != nullptr; }
	void wait() const {}
	T get()
	{
		shared_ptr<kos_shared_state<T>> s = std::move(st);
		return std::move(s->value);
	}
private:
	shared_ptr<kos_shared_state<T>> st;
};

template <class T> class promise {
public:
	promise() : st(make_shared<kos_shared_state<T>>()) {}
	promise(promise &&) = default;
	promise &operator=(promise &&) = default;
	future<T> get_future() { return future<T>(st); }
	void set_value(const T &v) { st->value = v; st->ready = true; }
	void set_value(T &&v) { st->value = std::move(v); st->ready = true; }
private:
	shared_ptr<kos_shared_state<T>> st;
};
}
#endif
#endif
