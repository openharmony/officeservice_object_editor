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

#ifndef OHOS_OBJECT_EDITOR_PACKAGE_FILE_WATCHER_H
#define OHOS_OBJECT_EDITOR_PACKAGE_FILE_WATCHER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <pthread.h>
#include <string>
#include <unistd.h>

namespace OHOS {
namespace ObjectEditor {

using EventCallback = std::function<void(uint32_t, const std::string&)>;

class FileWatcher {
public:
    FileWatcher(const std::string &filepath, EventCallback callback)
        : filepath_(filepath), callback_(callback) {}
    ~FileWatcher()
    {
        Stop();
    }
    bool Start();
    void Stop();

private:
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    static void* ThreadFuncStatic(void* arg);
    // Claims the watcher-thread join task under mutex_: resets watchThread_/
    // threadCreated_ exactly once so concurrent Stop()/Start() cannot
    // double-join. Returns the tid to join (0 = nothing to join). The caller
    // must pthread_join OUTSIDE mutex_.
    pthread_t ClaimJoinTask();
    // Creates the inotify fd, tags it for fdsan, and attaches the watch on
    // filepath_. Caller must hold mutex_. On failure the fd is closed and
    // inotifyFd_ reset to -1, leaving any thread residue claimable by a later
    // Stop()/Start().
    bool SetupWatchFd();
    // Creates and publishes the watcher thread in one mutex_ critical
    // section, after the stale thread (if any) has been joined outside the
    // lock by Start(). Re-arms running_ only inside this critical section —
    // never before the claimed stale thread is dead — and publishes
    // threadCreated_ strictly after a successful pthread_create so Stop()
    // can never observe it true with an uninitialized watchThread_. Must be
    // called with the starting_ latch held and outside mutex_.
    bool LaunchWatchThread();
    void CleanupResources();
    void WatchLoop();
    bool WaitForEvent();
    ssize_t ReadEvents(char *buffer, size_t bufferSize);
    void HandleReadError();
    void ProcessEvent(char *buffer, ssize_t len);
    int32_t inotifyFd_ = -1;
    int32_t watchDescriptor_ = -1;
    const std::string filepath_;
    const EventCallback callback_;
    pthread_t watchThread_ = 0;
    std::atomic<bool> running_ {false};
    std::atomic<bool> threadCreated_ {false};
    // Single-flight latch held for the whole Start() sequence (fd setup ->
    // residue claim -> stale join -> thread create). It keeps a concurrent
    // Start() from re-arming running_ while a claimed stale thread is still
    // alive: that thread exits only by observing running_ == false at its
    // loop check, so an early re-arm would make it unkillable and hang
    // Start()'s join forever.
    std::atomic<bool> starting_ {false};
    std::recursive_mutex mutex_;
};
} // namespace ObjectEditor
} // namespace OHOS
#endif // OHOS_OBJECT_EDITOR_PACKAGE_FILE_WATCHER_H
