/*
 * Copyright (c) Huawei Device Co., Ltd. 2026-2026. All rights reserved.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <sys/inotify.h>
#include <sys/select.h>
#include <iostream>

#include "file_watcher.h"
#include "hilog_object_editor.h"

namespace OHOS {
namespace ObjectEditor {
// LCOV_EXCL_START
namespace {
constexpr int32_t KB = 1024;
constexpr int32_t EVENT_SIZE_OFFSET = 16;
const uint64_t FILE_WATCHER_FD_TAG = fdsan_create_owner_tag(FDSAN_OWNER_TYPE_DEFAULT, 0xD005118);
}

// Sets up inotifyFd_ (inotify_init1 + fdsan tag) and attaches the watch.
// Must be called with mutex_ held; on failure the fd is closed and
// inotifyFd_ reset, leaving no fd residue behind.
bool FileWatcher::SetupWatchFd()
{
    inotifyFd_ = inotify_init1(IN_NONBLOCK);
    if (inotifyFd_ < 0) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "create inotify fd failed: %{public}s", strerror(errno));
        return false;
    }
    fdsan_exchange_owner_tag(inotifyFd_, 0, FILE_WATCHER_FD_TAG);
    watchDescriptor_ = inotify_add_watch(inotifyFd_, filepath_.c_str(),
        IN_MODIFY | IN_ATTRIB | IN_MOVE_SELF | IN_DELETE_SELF | IN_CLOSE_WRITE);
    if (watchDescriptor_ < 0) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "add watch failed: %{public}s", strerror(errno));
        fdsan_close_with_tag(inotifyFd_, FILE_WATCHER_FD_TAG);
        inotifyFd_ = -1;
        return false;
    }
    return true;
}

bool FileWatcher::Start()
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "in");
    if (callback_ == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "callback is nullptr");
        return false;
    }
    // Single-flight latch for the whole sequence. The stale-thread join below
    // can block for up to one select timeout, and a concurrent Start()
    // squeezing into that window would re-arm running_ while the stale
    // thread is still alive: that thread exits only by observing
    // running_ == false, so the early re-arm would make it unkillable and
    // hang our join forever. The guard releases the latch on every exit.
    bool expected = false;
    if (!starting_.compare_exchange_strong(expected, true)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "start already in progress");
        return false;
    }
    struct StartingGuard {
        explicit StartingGuard(std::atomic<bool> &flag) : flag_(flag) {}
        ~StartingGuard()
        {
            flag_.store(false);
        }
        std::atomic<bool> &flag_;
    } guard(starting_);
    pthread_t staleThread = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (running_.load()) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "watcher is running");
            return false;
        }
        if (!SetupWatchFd()) {
            return false;
        }
        // Claim a residue (a previous watcher thread that stopped itself on
        // an error path and was never reaped) only after fd setup succeeded:
        // the early returns above must leave the residue claimable by a later
        // Stop()/Start(), not discard the tid. The claim must precede
        // pthread_create below so the create cannot overwrite watchThread_
        // while the old tid is still unreaped.
        if (threadCreated_.load() && !pthread_equal(pthread_self(), watchThread_)) {
            staleThread = watchThread_;
            watchThread_ = 0;
            threadCreated_.store(false);
        }
        // running_ is deliberately NOT re-armed here: the claimed thread may
        // still be alive inside WatchLoop and exits only by observing
        // running_ == false at its loop check. Re-arming before it dies would
        // resurrect it into an unkillable loop and hang the join below.
    }
    // Join the stale thread outside mutex_: the watcher thread holds mutex_
    // inside ReadEvents' select, so joining under the lock would block every
    // other lock user for the whole join. running_ stays false for the whole
    // join (the latch excludes other Start()s, and only Start() re-arms it),
    // so the stale thread exits at its next loop check — at most one select
    // timeout — and the join is bounded.
    if (staleThread != 0) {
        int32_t joinRet = pthread_join(staleThread, nullptr);
        if (joinRet != 0) {
            OBJECT_EDITOR_LOGW(ObjectEditorDomain::PACKAGE, "join stale watcher failed: %{public}d", joinRet);
        }
    }
    if (!LaunchWatchThread()) {
        return false;
    }
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "start watch file: %{private}s", filepath_.c_str());
    return true;
}

// Creates and publishes the watcher thread in one mutex_ critical section,
// after the stale thread (if any) has been joined outside the lock by
// Start(). Must be called with the starting_ latch held and outside mutex_.
bool FileWatcher::LaunchWatchThread()
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    // Re-check before creating: a concurrent Stop() — or the claimed
    // thread's own error-path Stop — that ran during the join above went
    // through CleanupResources and closed the fd we just set up
    // (inotifyFd_ < 0). threadCreated_ cannot be set at this point (we
    // hold the only claim and the latch excludes other Start()s), but it
    // stays as an invariant guard: creating now would overwrite that
    // live tid and run two watchers on one fd set. Note !running_ is NOT
    // usable here — running_ has not been re-armed yet, so it is false
    // on every path.
    if (inotifyFd_ < 0 || threadCreated_.load()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "watcher state changed during start");
        return false;
    }
    running_.store(true);
    int32_t result = pthread_create(&watchThread_, nullptr, FileWatcher::ThreadFuncStatic, this);
    if (result != 0) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "create thread failed: %{public}d", result);
        running_.store(false);
        CleanupResources();
        return false;
    }
    // Published only after pthread_create succeeded, inside the same
    // critical section: Stop() can never observe threadCreated_ == true
    // with an uninitialized watchThread_.
    threadCreated_.store(true);
    return true;
}

pthread_t FileWatcher::ClaimJoinTask()
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!threadCreated_.load() || pthread_equal(pthread_self(), watchThread_)) {
        // Nothing to join, or Stop() reached from the watcher thread itself:
        // joining pthread_self() is undefined behavior per POSIX, so leave the
        // exiting thread to be reaped by a later Stop()/Start() instead.
        return 0;
    }
    pthread_t tid = watchThread_;
    watchThread_ = 0;
    threadCreated_.store(false);
    return tid;
}

void FileWatcher::Stop()
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "in");
    running_.store(false);
    // Claim the join task exactly once under mutex_ so that two concurrent
    // external Stop() calls cannot both pthread_join the same tid (UB). The
    // decision is based on threadCreated_, not running_: a watcher thread that
    // stopped itself leaves the flag set, and that zombie must be reaped here.
    pthread_t threadToJoin = ClaimJoinTask();
    // Join outside mutex_: the watcher thread holds mutex_ inside ReadEvents'
    // select loop; joining under the lock would deadlock until it times out.
    if (threadToJoin != 0) {
        int32_t joinRet = pthread_join(threadToJoin, nullptr);
        if (joinRet != 0) {
            OBJECT_EDITOR_LOGW(ObjectEditorDomain::PACKAGE, "join watcher failed: %{public}d", joinRet);
        }
    }
    CleanupResources();
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "stop watch file: %{private}s", filepath_.c_str());
}

void* FileWatcher::ThreadFuncStatic(void *arg)
{
    if (arg == nullptr) {
        return nullptr;
    }
    FileWatcher* self = static_cast<FileWatcher*>(arg);
    self->WatchLoop();
    return nullptr;
}

void FileWatcher::CleanupResources()
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (inotifyFd_ >= 0 && watchDescriptor_ >= 0) {
        inotify_rm_watch(inotifyFd_, watchDescriptor_);
        watchDescriptor_ = -1;
    }
    if (inotifyFd_ >= 0) {
        fdsan_close_with_tag(inotifyFd_, FILE_WATCHER_FD_TAG);
        inotifyFd_ = -1;
    }
    running_.store(false);
}

void FileWatcher::WatchLoop()
{
    constexpr size_t EVENT_SIZE = sizeof(struct inotify_event);
    constexpr size_t BUFFER_SIZE = KB * (EVENT_SIZE + EVENT_SIZE_OFFSET);
    char buffer[BUFFER_SIZE] = {0};
    while (running_.load()) {
        ssize_t len = ReadEvents(buffer, BUFFER_SIZE);
        if (len <= 0) {
            continue;
        }
        ProcessEvent(buffer, len);
    }
}

ssize_t FileWatcher::ReadEvents(char *buffer, size_t bufferSize)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (inotifyFd_ < 0) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "inotify fd not initialized");
        return -1;
    }
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(inotifyFd_, &fds);

    struct timeval timeout;
    timeout.tv_sec = 1;
    timeout.tv_usec = 0;
    int32_t ret = select(inotifyFd_ + 1, &fds, nullptr, nullptr, &timeout);
    if (ret < 0) {
        if (errno == EINTR) {
            return ret;
        }
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "select failed: %{public}s", strerror(errno));
        Stop();
        return ret;
    }
    if (ret == 0) {
        OBJECT_EDITOR_LOGD(ObjectEditorDomain::PACKAGE, "no event");
        return ret;
    }
    if (!FD_ISSET(inotifyFd_, &fds)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "inotify fd not set");
        return -1;
    }
    ssize_t len = read(inotifyFd_, buffer, bufferSize);
    if (len < 0) {
        HandleReadError();
    } else if (len == 0) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "inotify fd closed");
        Stop();
    }
    return len;
}

void FileWatcher::HandleReadError()
{
    switch (errno) {
        case EINTR:
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "read interrupted");
            break;
        case EAGAIN:
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "not data available");
            break;
        default:
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "read error: %{public}s", strerror(errno));
            Stop();
            break;
    }
}

bool FileWatcher::WaitForEvent()
{
    return false;
}

void FileWatcher::ProcessEvent(char *buffer, ssize_t len)
{
    char* end = buffer + len;
    char* ptr = buffer;
    while (ptr < end) {
        if (ptr + sizeof(struct inotify_event) > end) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "insufficient data");
            Stop();
            return;
        }
        struct inotify_event* event = reinterpret_cast<struct inotify_event*>(ptr);
        if (event == nullptr) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "invalid event");
            Stop();
            return;
        }
        size_t event_size = sizeof(struct inotify_event) + event->len;
        if (ptr + event_size > end) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "event length exceeds buffer");
            Stop();
            return;
        }
        if (event->mask & (IN_DELETE_SELF | IN_MOVE_SELF)) {
            OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "file moved or deleted");
            Stop();
            return;
        }
        if (callback_ != nullptr && (event->mask & IN_CLOSE_WRITE)) {
            callback_(event->mask, filepath_);
        }
        ptr += event_size;
    }
}

// LCOV_EXCL_END
} // namespace ObjectEditor
} // namespace OHOS
