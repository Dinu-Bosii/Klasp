#pragma once
#include <windows.h>
#include <type_traits>

namespace vstmic {
// Fixed-width words in the Windows shared mapping. Atomicity is per word.
// There are no process-local locks or pointers in the mapped data.
template<class T>
class alignas(4) SharedWord {
    mutable LONG bits;
public:
    SharedWord() = default;
    SharedWord(const SharedWord&) = delete;
    SharedWord& operator=(const SharedWord&) = delete;
    operator T() const noexcept { return static_cast<T>(ReadAcquire(&bits)); }
    void operator=(T value) noexcept { InterlockedExchange(&bits, static_cast<LONG>(value)); }
    bool replace(LONG expected, LONG value) noexcept requires std::is_same_v<T, LONG> {
        return InterlockedCompareExchange(&bits, value, expected) == expected;
    }
    void toggle() noexcept requires std::is_same_v<T, LONG> { InterlockedXor(&bits, 1); }
    void increment() noexcept requires std::is_same_v<T, LONG> { InterlockedIncrement(&bits); }
};
using Counter = SharedWord<LONG>;
static_assert(sizeof(Counter) == sizeof(LONG));
}
