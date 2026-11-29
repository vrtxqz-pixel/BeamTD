// Desktop runner of the obey phone builder (native/obey_build.h):
//   obey_cli <zip> <outdir> [--voxel 0.1|0.2|0.4] [--xml NAME] [--layers "A B"] [--data DATA.zip ...] [--budget-mb N] [--cancel-after-ms N]
//   obey_cli --levels <zip>: the levels the import screen offers (native/obey_levels.h), one per line
// Prints the time, the peak of the tracked allocations, the counts and the error.
// Exit 0 when the build succeeded, 1 when it failed, 2 on usage errors.
#include <pthread.h>
#include <time.h>

#include "../native/obey_build.h"
#include "../native/obey_levels.h"

struct Job {
    const char* zip;
    const char* out;
    obey::Options o;
    obey::Progress prog;
    obey::Result res;
    bool ok;
    int done;
};

static void* run(void* arg) {
    Job* j = (Job*)arg;
    j->ok = obey::build(j->zip, j->out, j->o, &j->prog, &j->res);
    __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    return nullptr;
}

static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char** argv) {
    if (argc == 3 && !strcmp(argv[1], "--levels")) {
        obey::Levels lv;
        obey::Err e = obey::Err();
        if (!obey::levelsOf(argv[2], lv, e)) {
            printf("error %s\n", e.msg);
            return 1;
        }
        for (int i = 0; i < lv.n; ++i) printf("level %s\t%s\n", lv.l[i].scene, lv.l[i].layers);
        return 0;
    }
    if (argc < 3) {
        fprintf(stderr, "usage: obey_cli <zip> <outdir> [--voxel 0.1|0.2|0.4] [--xml NAME] [--layers \"A B\"] [--data DATA.zip ...] [--budget-mb N] [--cancel-after-ms N]\n");
        return 2;
    }
    static Job j;
    memset(&j.prog, 0, sizeof j.prog);
    j.zip = argv[1];
    j.out = argv[2];
    long cancelMs = -1;
    for (int i = 3; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--voxel")) {
            double v = atof(argv[i + 1]);
            j.o.step = v < 0.15 ? 1 : v < 0.3 ? 2 : 4;
            if (v != 0.1 && v != 0.2 && v != 0.4) j.o.step = 3;  // refused by build()
        } else if (!strcmp(argv[i], "--layers")) {
            j.o.layers = argv[i + 1];
        } else if (!strcmp(argv[i], "--xml")) {
            j.o.xml = argv[i + 1];
        } else if (!strcmp(argv[i], "--budget-mb")) {
            j.o.memBudget = (size_t)atol(argv[i + 1]) << 20;
        } else if (!strcmp(argv[i], "--cancel-after-ms")) {
            cancelMs = atol(argv[i + 1]);
        } else if (!strcmp(argv[i], "--data")) {
            static const char* data[obey::kMaxDataPacks + 1];
            if (j.o.ndata > obey::kMaxDataPacks) {
                fprintf(stderr, "too many --data\n");
                return 2;
            }
            data[j.o.ndata++] = argv[i + 1];  // one over the cap reaches build(), which refuses it
            j.o.data = data;
        } else {
            fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }
    double t0 = now();
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 << 20);  // a phone thread's stack
    pthread_create(&th, &at, run, &j);
    int lastStage = -1;
    double cancelAt = -1;
    while (!__atomic_load_n(&j.done, __ATOMIC_ACQUIRE)) {
        timespec ts = {0, 2000000};
        nanosleep(&ts, nullptr);
        double el = now() - t0;
        int st = __atomic_load_n(&j.prog.stage, __ATOMIC_RELAXED);
        if (st != lastStage) {
            fprintf(stderr, "%7.2fs stage %d\n", el, st);
            lastStage = st;
        }
        if (cancelMs >= 0 && el * 1000 >= cancelMs && cancelAt < 0) {
            __atomic_store_n(&j.prog.cancel, 1, __ATOMIC_RELAXED);
            cancelAt = el;
        }
    }
    pthread_join(th, nullptr);
    double secs = now() - t0;
    printf("seconds %.2f\n", secs);
    if (cancelAt >= 0) printf("cancel_latency_ms %.0f\n", (secs - cancelAt) * 1000);
    printf("peak_mb %.1f\n", obey::mem().peak / 1048576.0);
    printf("leaked_bytes %zu\n", obey::mem().used);
    if (!j.ok) {
        printf("error %s\n", j.res.err);
        return 1;
    }
    const obey::Result& r = j.res;
    printf("mod %s \"%s\"\nscene_sha256 %s\nscene_bytes %lld raw_bytes %lld\n", r.modId, r.name, r.sceneSha256, (long long)r.sceneBytes,
           (long long)r.rawBytes);
    printf("shapes %d palettes %d lights %d loose %d vehicles %d wheels %d joints %d ropes %d waters %d locations %d\n", r.shapes, r.palettes,
           r.lights, r.loose, r.vehicles, r.wheels, r.joints, r.ropes, r.waters, r.locations);
    return 0;
}
