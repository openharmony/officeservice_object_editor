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

#include "object_editor_extension_death_recipient.h"
#include "iobject_editor_service.h"
#include "object_editor_client.h"

namespace OHOS {
namespace ObjectEditor {
ObjectEditorExtensionDeathRecipient::ObjectEditorExtensionDeathRecipient(
    struct ContentEmbed_ExtensionProxy *proxy) : proxy_(proxy), ctx_(std::make_shared<ExtensionDeathCtx>())
{
}

ObjectEditorExtensionDeathRecipient::ObjectEditorExtensionDeathRecipient(
    struct ContentEmbed_ExtensionProxy *proxy, const std::shared_ptr<ExtensionDeathCtx> &ctx)
    : proxy_(proxy), ctx_(ctx)
{
}

ObjectEditorExtensionDeathRecipient::~ObjectEditorExtensionDeathRecipient()
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT, "destructor");
}

void ObjectEditorExtensionDeathRecipient::OnRemoteDied(const OHOS::wptr<OHOS::IRemoteObject> &remoteObject)
{
    OBJECT_EDITOR_LOGW(ObjectEditorDomain::CLIENT, "extension remote died");
    // snapshot proxy_ and mark the dispatch under
    // the shared ctx lock. The destroy path either sees dispatchCount > 0 and
    // refuses (deleting the proxy would free the memory this callback is
    // about to read - RemoveDeathRecipient does not join a running callback),
    // or it invalidates the ctx first and this dispatch bails out before
    // touching the proxy at all.
    struct ContentEmbed_ExtensionProxy *proxy = nullptr;
    std::shared_ptr<ExtensionDeathCtx> ctx = ctx_;
    {
        std::lock_guard<std::mutex> lock(ctx->mutex);
        if (!ctx->invalidated) {
            proxy = proxy_;
            ++ctx->dispatchCount;
        }
    }
    if (proxy == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT, "proxy is null or invalidated");
        return;
    }
    // The user callback and the QueryExtensionStopReason IPC it is wrapped
    // with run outside the ctx lock (constitution: callbacks run lock-free).
    NotifyExtensionAbnormalExit(proxy);
    {
        std::lock_guard<std::mutex> lock(ctx->mutex);
        --ctx->dispatchCount;
    }
}

void ObjectEditorExtensionDeathRecipient::NotifyExtensionAbnormalExit(
    struct ContentEmbed_ExtensionProxy *proxy)
{
    OH_ContentEmbed_ClientCallbackOnErrorFunc onErrorFunc = nullptr;
    {
        auto lock = ObjectEditorClient::GetInstance().AcquireCallbackLock();
        onErrorFunc = proxy->onErrorFunc;
    }
    if (onErrorFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT, "onErrorFunc is null");
        return;
    }
    if (proxy->objectEditorService != nullptr) {
        sptr<IRemoteObject> oeExtensionRemoteObject = proxy->objectEditorService->GetRemoteObject();
        if (oeExtensionRemoteObject == nullptr) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT, "extension remote object is null");
            onErrorFunc(proxy, ContentEmbed_ErrorCode::CE_ERR_EXTENSION_ABNORMAL_EXIT);
            return;
        }
        ExtensionStopReason stopReason = ExtensionStopReason::UNKNOWN;
        ObjectEditorClient::GetInstance().QueryExtensionStopReason(oeExtensionRemoteObject, stopReason);
        OBJECT_EDITOR_LOGI(ObjectEditorDomain::CLIENT, "extension stop reason: %{public}d",
            static_cast<int>(stopReason));
        if (stopReason == ExtensionStopReason::SA_CLEAN_IDLE) {
            return;
        }
    }
    onErrorFunc(proxy, ContentEmbed_ErrorCode::CE_ERR_EXTENSION_ABNORMAL_EXIT);
}

} // namespace ObjectEditor
} // namespace OHOS
