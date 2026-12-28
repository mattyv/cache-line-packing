// Give both workers (including their ring, input and latency arrays) reserved pages.
#include <linux/mman.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

constexpr size_t stack_bytes = 2 * 1024 * 1024;
static char* stacks;

static void setup_stacks() {
    auto start = now_ns();
    stacks = static_cast<char*>(mmap(nullptr, 2*stack_bytes, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB | MAP_HUGE_2MB, -1, 0));
    if (stacks == MAP_FAILED) { perror("mmap huge stacks"); exit(1); }
    memset(stacks, 0, 2*stack_bytes);
    if (mlockall(MCL_CURRENT | MCL_FUTURE)) { perror("mlockall"); exit(1); }
    fprintf(stderr, "pid=%d huge stack setup and mlockall succeeded in %llu ns\n",
            getpid(), (unsigned long long)(now_ns()-start));
    char cmd[512];
    snprintf(cmd, sizeof cmd,
        "exec >&2; prlimit --pid %1$d --memlock && "
        "grep -E '^(AnonHugePages|Locked|Swap):' /proc/%1$d/smaps_rollup && "
        "grep -E '^(VmLck|HugetlbPages):' /proc/%1$d/status && "
        "grep -Eq '^HugetlbPages:[[:space:]]+4096 kB' /proc/%1$d/status", getpid());
    if (system(cmd)) exit(1);
}

static void pthread_check(int err) {
    if (err) { fprintf(stderr, "%s\n", strerror(err)); exit(1); }
}

template<class F>
static pthread_t start_worker(int index, F& fn) {
    pthread_attr_t attr;
    pthread_t id;
    pthread_check(pthread_attr_init(&attr));
    pthread_check(pthread_attr_setstack(&attr, stacks + index*stack_bytes, stack_bytes));
    pthread_check(pthread_create(&id, &attr, [](void* f) -> void* {
        (*static_cast<F*>(f))();
        return nullptr;
    }, &fn));
    pthread_check(pthread_attr_destroy(&attr));
    return id;
}
