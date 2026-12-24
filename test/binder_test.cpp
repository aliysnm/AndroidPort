#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <binder/Binder.h>
#include <binder/IPCThreadState.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <binder/ProcessState.h>
#include <cutils/ashmem.h>
#include <utils/String16.h>

using namespace android;

enum {
    OP_ADD = IBinder::FIRST_CALL_TRANSACTION,
    OP_MEMORY,
    OP_EXIT
};

static volatile bool death_received;

class TestService : public BBinder {
protected:
    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags) {
        if (code == OP_ADD) {
            int32_t a = data.readInt32();
            int32_t b = data.readInt32();
            reply->writeInt32(a + b);
            reply->writeInt32(getpid());
            reply->writeInt32(IPCThreadState::self()->getCallingPid());
            return NO_ERROR;
        }
        if (code == OP_MEMORY) {
            int fd = ashmem_create_region("test", 4096);
            void* p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p == MAP_FAILED) return UNKNOWN_ERROR;
            strcpy((char*) p, "shared memory working");
            munmap(p, 4096);
            reply->writeFileDescriptor(fd, true);
            return NO_ERROR;
        }
        if (code == OP_EXIT) {
            exit(0);
        }
        return BBinder::onTransact(code, data, reply, flags);
    }
};

class DeathWatcher : public IBinder::DeathRecipient {
public:
    virtual void binderDied(const wp<IBinder>& who) {
        death_received = true;
    }
};

static int server() {
    status_t status = defaultServiceManager()->addService(String16("compat.test"), new TestService());
    if (status != NO_ERROR) {
        printf("registration error %d\n", status);
        return 1;
    }
    ProcessState::self()->startThreadPool();
    IPCThreadState::self()->joinThreadPool();
    return 0;
}

static int client() {
    sp<IBinder> svc = defaultServiceManager()->getService(String16("compat.test"));
    if (svc == NULL) {
        printf("service not found\n");
        return 1;
    }

    for (int kind = 0; kind < 200; kind++) {
        Parcel req, response;
        req.writeInt32(kind);
        req.writeInt32(23);
        status_t status = svc->transact(OP_ADD, req, &response);
        int32_t total = response.readInt32();
        int32_t is_peer = response.readInt32();
        int32_t selfVal = response.readInt32();
        if (status != NO_ERROR || total != kind + 23 || is_peer == getpid() || selfVal != getpid()) {
            printf("call error kind=%d status=%d total=%d peer=%d self=%d/%d\n",
                    kind, status, total, is_peer, selfVal, getpid());
            return 1;
        }
    }
    printf("200 calls ok\n");

    {
        Parcel req, response;
        status_t status = svc->transact(OP_MEMORY, req, &response);
        int fd = response.readFileDescriptor();
        void* p = fd >= 0 ? mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (status != NO_ERROR || p == MAP_FAILED) {
            printf("memory error status=%d fd=%d\n", status, fd);
            return 1;
        }
        printf("%s\n", (const char*) p);
        munmap(p, 4096);
    }

    sp<DeathWatcher> watcherRef = new DeathWatcher();
    svc->linkToDeath(watcherRef);
    ProcessState::self()->startThreadPool();
    {
        Parcel req, response;
        svc->transact(OP_EXIT, req, &response, IBinder::FLAG_ONEWAY);
        IPCThreadState::self()->flushCommands();
    }
    for (int i = 0; i < 500 && !death_received; i++) usleep(10000);
    printf("%s\n", death_received ? "death notification received" : "death notification not received");

    {
        Parcel req, response;
        status_t status = svc->transact(OP_ADD, req, &response);
        printf("call to dead service: %s\n", status == DEAD_OBJECT ? "DEAD_OBJECT" : "beklenmeyen");
    }
    return death_received ? 0 : 1;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    return argc > 1 && strcmp(argv[1], "server") == 0 ? server() : client();
}
