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
#ifndef OHOS_OBJECT_EDITOR_OBJECT_EDITOR_EXTENSION_DEATH_RECIPIENT_H
#define OHOS_OBJECT_EDITOR_OBJECT_EDITOR_EXTENSION_DEATH_RECIPIENT_H

#include <memory>
#include <mutex>
#include "iremote_object.h"
#include "native_object_editor_types.h"
#include "hilog_object_editor.h"

namespace OHOS {
namespace ObjectEditor {

// Shared per-proxy dispatch coordination state for the extension death
// notification path (FCT CONC-20261008 bug13): every recipient ever
// registered for one ContentEmbed_ExtensionProxy shares the same ctx (handed
// out by ObjectEditorClient::GetOrCreateExtensionDeathCtx), so
// OH_ContentEmbed_DestroyExtensionProxy can atomically refuse the destroy
// while any OnRemoteDied dispatch is in flight and mark the ctx invalidated
// before deleting the proxy - no matter which recipient instance (possibly
// several after re-registration) is dispatching, and even after StopWork has
// cleared proxy->deathRecipient.
struct ExtensionDeathCtx {
    // Leaf lock: taken only inside OnRemoteDied (snapshot on entry, count
    // decrement on exit) and inside PrepareExtensionDeathCtxForDestroy.
    // Never held while calling user callbacks or binder IPC. The only
    // allowed nesting is extensionDeathCtxMutex_ -> mutex, never reversed.
    std::mutex mutex;
    // Number of OnRemoteDied dispatches currently running with a live proxy
    // snapshot. > 0 blocks proxy destruction.
    uint32_t dispatchCount {0};
    // Set by the destroy path before the proxy is freed; dispatches that
    // observe it bail out without touching the proxy.
    bool invalidated {false};
};

class ObjectEditorExtensionDeathRecipient : public IRemoteObject::DeathRecipient {
public:
    // Test/compat constructor: creates a PRIVATE ctx that the destroy path
    // cannot see. Production code must use the two-argument constructor with
    // the shared ctx from GetOrCreateExtensionDeathCtx (see bug13).
    explicit ObjectEditorExtensionDeathRecipient(struct ContentEmbed_ExtensionProxy *proxy);
    // ctx must be the one handed out by
    // ObjectEditorClient::GetOrCreateExtensionDeathCtx for this proxy so all
    // recipients of the proxy coordinate through one shared state.
    ObjectEditorExtensionDeathRecipient(struct ContentEmbed_ExtensionProxy *proxy,
        const std::shared_ptr<ExtensionDeathCtx> &ctx);
    ~ObjectEditorExtensionDeathRecipient();
    void OnRemoteDied(const wptr<IRemoteObject> &remote) override;
private:
    void NotifyExtensionAbnormalExit(struct ContentEmbed_ExtensionProxy *proxy);
    struct ContentEmbed_ExtensionProxy *proxy_ {nullptr};
    std::shared_ptr<ExtensionDeathCtx> ctx_;
};

} // namespace ObjectEditor
} // namespace OHOS
#endif // OHOS_OBJECT_EDITOR_OBJECT_EDITOR_EXTENSION_DEATH_RECIPIENT_H
