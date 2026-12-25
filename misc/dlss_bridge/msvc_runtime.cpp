// The part of Microsoft's C++ runtime that is normally linked into every DLL. NVIDIA's link library needs it, and it only
// comes with Visual Studio, so this file provides it for clang and lld on Linux. The rest of the runtime is loaded from
// vcruntime140.dll and msvcp140.dll (Visual C++ Redistributable, which AMD's and Intel's files need as well).

#include <stddef.h>
#include <stdint.h>

extern "C" {

__declspec(dllimport) void *malloc(size_t);
__declspec(dllimport) void free(void *);
__declspec(dllimport) void Sleep(unsigned long);

typedef void (*Function)();
typedef int (*IntFunction)();
struct OnExitTable {
	void *entries[3];
};
__declspec(dllimport) int _initialize_onexit_table(OnExitTable *);
__declspec(dllimport) int _register_onexit_function(OnExitTable *, IntFunction);
__declspec(dllimport) int _execute_onexit_table(OnExitTable *);

int _fltused = 0x9875;

// Stack check (/GS). The check must keep rax, which holds the caller's return value.
uint64_t __security_cookie = 0x00002B992DDFA232ull;
__attribute__((naked)) void __security_check_cookie(uint64_t) {
	__asm__("cmpq __security_cookie(%rip), %rcx\n"
			"jne 1f\n"
			"ret\n"
			"1: movl $2, %ecx\n" // FAST_FAIL_STACK_COOKIE_CHECK_FAILURE
			"int $0x29\n");
}

// Exception handlers of functions with a stack check: the first has nothing to handle, the second passes on.
int __GSHandlerCheck(void *, void *, void *, void *) {
	return 1; // ExceptionContinueSearch
}
__attribute__((naked)) void __GSHandlerCheck_EH() {
	__asm__("jmp __CxxFrameHandler3");
}

// Control flow guard: no check.
static void guard_check_nothing(uintptr_t) {}
void (*__guard_check_icall_fptr)(uintptr_t) = guard_check_nothing;

// Thread-local storage.
unsigned long _tls_index = 0;
__declspec(allocate(".tls")) char _tls_start = 0;
__declspec(allocate(".tls$ZZZ")) char _tls_end = 0;
__declspec(allocate(".CRT$XLA")) const uintptr_t tls_callbacks_start = 0;
__attribute__((used)) __declspec(allocate(".CRT$XLZ")) const uintptr_t tls_callbacks_end = 0;
struct TlsDirectory {
	const void *start;
	const void *end;
	unsigned long *index;
	const void *callbacks;
	uint32_t zero_fill;
	uint32_t characteristics;
};
extern const TlsDirectory _tls_used;
const TlsDirectory _tls_used = { &_tls_start, &_tls_end, &_tls_index, &tls_callbacks_start + 1, 0, 0 };

// Static variables inside functions that several threads may reach first ("magic statics").
__declspec(thread) int _Init_thread_epoch = INT32_MIN;
static int global_epoch = INT32_MIN;
static volatile long thread_lock = 0;

static void lock() {
	while (__atomic_exchange_n(&thread_lock, 1, __ATOMIC_ACQUIRE) != 0) {
		Sleep(0);
	}
}
static void unlock() {
	__atomic_store_n(&thread_lock, 0, __ATOMIC_RELEASE);
}
void _Init_thread_header(int *p_once) {
	lock();
	while (*p_once == -1) { // Another thread is at it.
		unlock();
		Sleep(1);
		lock();
	}
	if (*p_once == 0) {
		*p_once = -1;
	} else {
		_Init_thread_epoch = global_epoch;
	}
	unlock();
}
void _Init_thread_footer(int *p_once) {
	lock();
	*p_once = ++global_epoch;
	_Init_thread_epoch = global_epoch;
	unlock();
}

static OnExitTable exit_table = {};
int atexit(Function p_function) {
	return _register_onexit_function(&exit_table, (IntFunction)p_function);
}

// Constructors of static objects, collected by the linker between these marks.
__declspec(allocate(".CRT$XIA")) const IntFunction c_start = nullptr;
__declspec(allocate(".CRT$XIZ")) const IntFunction c_end = nullptr;
__declspec(allocate(".CRT$XCA")) const Function cpp_start = nullptr;
__declspec(allocate(".CRT$XCZ")) const Function cpp_end = nullptr;

int _DllMainCRTStartup(void *p_module, unsigned long p_reason, void *p_reserved) {
	if (p_reason == 1) { // Process attach.
		__security_cookie = (__security_cookie ^ __builtin_ia32_rdtsc() ^ (uintptr_t)p_module) & 0x0000FFFFFFFFFFFFull;
		_initialize_onexit_table(&exit_table);
		for (const IntFunction *f = &c_start; f < &c_end; f++) {
			if (*f != nullptr && (*f)() != 0) {
				return 0;
			}
		}
		for (const Function *f = &cpp_start; f < &cpp_end; f++) {
			if (*f != nullptr) {
				(*f)();
			}
		}
	} else if (p_reason == 0 && p_reserved == nullptr) { // Unloaded while the program goes on.
		_execute_onexit_table(&exit_table);
	}
	return 1;
}

} // extern "C"

void *operator new(size_t p_size) {
	return malloc(p_size);
}
void operator delete(void *p_memory) noexcept {
	free(p_memory);
}
