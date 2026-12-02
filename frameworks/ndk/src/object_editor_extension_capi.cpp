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

#include <memory>
#include <mutex>
#include "native_object_editor_types.h"
#include "content_embed_extension.h"
#include "object_editor_extension.h"
#include "object_editor_config.h"

#include <hitrace_meter.h>
#include "want_manager.h"
#include "image_packer.h"
#include "start_options_impl.h"
#include "system_utils.h"

// LCOV_EXCL_START
using namespace OHOS::ObjectEditor;
namespace {
ContentEmbed_ErrorCode PinCallbackSnapshot(ContentEmbed_ObjectHandle object,
    const std::shared_ptr<ContentEmbed_ExtensionInstance> &ceInstance,
    OHOS::sptr<IObjectEditorClientCallback> &clientCb, ContentEmbed_Document *&ceDocument,
    std::shared_ptr<ContentEmbed_Object> &objectRef)
{
    clientCb = nullptr;
    ceDocument = nullptr;
    objectRef = nullptr;
    {
        std::lock_guard<std::mutex> lock(ceInstance->objectsMutex);
        for (auto &entry : ceInstance->objects) {
            if (entry.second.get() == object) {
                objectRef = entry.second;
                clientCb = object->clientCb;
                ceDocument = object->document.get();
                break;
            }
        }
    }
    if (objectRef == nullptr) {
        OBJECT_EDITOR_LOGW(ObjectEditorDomain::CLIENT,
            "object handle is stale: not found in objects map, already closed or never published");
        return CE_ERR_PARAM_INVALID;
    }
    if (clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "clientCb is null");
        return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
    }
    if (ceDocument == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "document is null");
        return CE_ERR_NULL_POINTER;
    }
    return CE_ERR_OK;
}
}

namespace {
// Publish an object-level callback under the owning instance's objectsMutex:
// the extension-side readers (GetSnapshot/DoEdit/
// GetCapability/...) read these fields while holding that mutex, so an
// unlocked write here races with them (torn or NULL-then-valid pointer that
// the reader then calls -> crash). An object with a null ceInstance was
// never published into any objects map, no reader can reach it, so the
// plain write stays safe for such unpublished objects.
template <typename CallbackT>
inline void SetObjectCallbackLocked(ContentEmbed_Object *object,
    CallbackT ContentEmbed_Object::*field, CallbackT value)
{
    if (object->ceInstance == nullptr) {
        object->*field = value;
        return;
    }
    std::lock_guard<std::mutex> lock(object->ceInstance->objectsMutex);
    object->*field = value;
}
}

#ifdef __cplusplus
extern "C" {
#endif

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnCreateFunc(
    ContentEmbed_ExtensionInstanceHandle instance, OH_ContentEmbed_Extension_OnCreateFunc onCreateFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onCreateFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onCreateFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    instance->onCreateFunc = onCreateFunc;
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnDestroyFunc(
    ContentEmbed_ExtensionInstanceHandle instance, OH_ContentEmbed_Extension_OnDestroyFunc onDestroyFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onDestroyFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onDestroyFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    instance->onDestroyFunc = onDestroyFunc;
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnObjectAttachFunc(
    ContentEmbed_ExtensionInstanceHandle instance, OH_ContentEmbed_Extension_OnObjectAttachFunc onObjectAttachFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onObjectAttachFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onObjectAttachFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(instance->objectsMutex);
        instance->onObjectAttachFunc = onObjectAttachFunc;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_UnRegisterOnObjectAttachFunc(
    ContentEmbed_ExtensionInstanceHandle instance)
{
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(instance->objectsMutex);
        instance->onObjectAttachFunc = nullptr;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnObjectDetachFunc(
    ContentEmbed_ExtensionInstanceHandle instance, OH_ContentEmbed_Extension_OnObjectDetachFunc onObjectDetachFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onObjectDetachFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onObjectDetachFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(instance->objectsMutex);
        instance->onObjectDetachFunc = onObjectDetachFunc;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_UnRegisterOnObjectDetachFunc(
    ContentEmbed_ExtensionInstanceHandle instance)
{
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(instance->objectsMutex);
        instance->onObjectDetachFunc = nullptr;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnWriteToDataStreamFunc(
    ContentEmbed_ObjectHandle object,
    OH_ContentEmbed_Extension_OnWriteToDataStreamFunc onWriteToDataStreamFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onWriteToDataStreamFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onWriteToDataStreamFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    SetObjectCallbackLocked(object, &ContentEmbed_Object::onWriteToDataStreamFunc, onWriteToDataStreamFunc);
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnGetSnapshotFunc(
    ContentEmbed_ObjectHandle object, OH_ContentEmbed_Extension_OnGetSnapshotFunc onGetSnapshotFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onGetSnapshotFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onGetSnapshotFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    SetObjectCallbackLocked(object, &ContentEmbed_Object::onGetSnapshotFunc, onGetSnapshotFunc);
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnDoEditFunc(ContentEmbed_ObjectHandle object,
    OH_ContentEmbed_Extension_OnDoEditFunc onDoEditFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onDoEditFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onDoEditFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    SetObjectCallbackLocked(object, &ContentEmbed_Object::onDoEditFunc, onDoEditFunc);
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnGetEditStatusFunc(ContentEmbed_ObjectHandle object,
    OH_ContentEmbed_Extension_OnGetEditStatusFunc onGetEditStatusFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onGetEditStatusFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onGetEditStatusFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    SetObjectCallbackLocked(object, &ContentEmbed_Object::onGetEditStatusFunc, onGetEditStatusFunc);
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_RegisterOnGetCapabilityFunc(ContentEmbed_Object *object,
    OH_ContentEmbed_Extension_OnGetCapabilityFunc onGetCapabilityFunc)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (onGetCapabilityFunc == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "onGetCapabilityFunc is null");
        return CE_ERR_PARAM_INVALID;
    }
    SetObjectCallbackLocked(object, &ContentEmbed_Object::onGetCapabilityFunc, onGetCapabilityFunc);
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_GetContentEmbedContext(ContentEmbed_ExtensionInstanceHandle instance,
    ContentEmbed_ExtensionContextHandle *ceContext)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "param is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (ceContext == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceContext is null");
        return CE_ERR_PARAM_INVALID;
    }
    *ceContext = nullptr;
    std::shared_ptr<OHOS::AbilityRuntime::ObjectEditorExtension> extensionInstance =
        std::static_pointer_cast<OHOS::AbilityRuntime::ObjectEditorExtension>(instance->extension.lock());
    if (extensionInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "extensionInstance is null");
        return CE_ERR_NULL_POINTER;
    }
    auto ceCtx = extensionInstance->GetCEContext();
    if (ceCtx == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "GetCEContext is null");
        return CE_ERR_NULL_POINTER;
    }
    *ceContext = ceCtx.get();
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_GetContext(ContentEmbed_ExtensionContextHandle ceContext,
    AbilityRuntime_ContextHandle *context)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (ceContext == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceContext is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (context == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_PARAM_INVALID;
    }
    *context = static_cast<AbilityRuntime_ContextHandle>(ceContext);
    if (*context == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_NULL_POINTER;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_GetExtensionInstance(
    AbilityRuntime_ExtensionInstanceHandle baseInstance,
    ContentEmbed_ExtensionInstanceHandle *ceInstance)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (baseInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "baseInstance is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (ceInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceInstance is null");
        return CE_ERR_PARAM_INVALID;
    }
    *ceInstance = static_cast<ContentEmbed_ExtensionInstanceHandle>(baseInstance);
    if (*ceInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceInstance is null");
        return CE_ERR_NULL_POINTER;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_GetContentEmbedDocument(
    ContentEmbed_ObjectHandle object, ContentEmbed_Document **ceDocument)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (ceDocument == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceDocument is null");
        return CE_ERR_PARAM_INVALID;
    }
    *ceDocument = (object->document).get();
    if (*ceDocument == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "document is null");
        return CE_ERR_NULL_POINTER;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_CallbackToOnUpdate(ContentEmbed_ObjectHandle object)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (object->clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "clientCb is null");
        return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
    }
    auto ceInstance = object->ceInstance;
    if (ceInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceInstance is null");
        return CE_ERR_NULL_POINTER;
    }
    OHOS::sptr<IObjectEditorClientCallback> clientCb = nullptr;
    ContentEmbed_Document *ceDocument = nullptr;
    std::shared_ptr<ContentEmbed_Object> objectRef = nullptr;
    ContentEmbed_ErrorCode ret = PinCallbackSnapshot(object, ceInstance, clientCb, ceDocument, objectRef);
    if (ret != CE_ERR_OK) {
        return ret;
    }
    auto errCode = clientCb->OnUpdate(ceDocument->oeDocumentInner);
    if (errCode != OHOS::ERR_OK) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "failed: %{public}d", errCode);
        return CE_ERR_CLIENT_CALLBACK_FAILED;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_CallbackToOnError(ContentEmbed_ObjectHandle object,
    ContentEmbed_ErrorCode code)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (object->clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "clientCb is null");
        return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
    }
    // snapshot clientCb under the instance mutex
    // so the read is symmetric with the objectsMutex-held writes; invoke the
    // binder callback outside the lock to survive re-entry into the extension.
    auto ceInstance = object->ceInstance;
    if (ceInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceInstance is null");
        return CE_ERR_NULL_POINTER;
    }
    OHOS::sptr<IObjectEditorClientCallback> clientCb = nullptr;
    {
        std::lock_guard<std::mutex> lock(ceInstance->objectsMutex);
        clientCb = object->clientCb;
    }
    if (clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "clientCb is null");
        return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
    }
    auto errCode = clientCb->OnError(code);
    if (errCode != OHOS::ERR_OK) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "failed: %{public}d", errCode);
        return CE_ERR_CLIENT_CALLBACK_FAILED;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_CallbackToOnEditingFinished(ContentEmbed_ObjectHandle object,
    bool dataModified)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (object->clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "clientCb is null");
        return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
    }
    // snapshot clientCb under the instance mutex
    // so the read is symmetric with the objectsMutex-held writes; invoke the
    // binder callback outside the lock to survive re-entry into the extension.
    auto ceInstance = object->ceInstance;
    if (ceInstance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "ceInstance is null");
        return CE_ERR_NULL_POINTER;
    }
    OHOS::sptr<IObjectEditorClientCallback> clientCb = nullptr;
    {
        std::lock_guard<std::mutex> lock(ceInstance->objectsMutex);
        clientCb = object->clientCb;
    }
    if (clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "clientCb is null");
        return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
    }

    auto errCode = clientCb->OnStopEdit(dataModified);
    if (errCode != OHOS::ERR_OK) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "failed: %{public}d", errCode);
        return CE_ERR_CLIENT_CALLBACK_FAILED;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_CallbackToOnExtensionStopped(
    ContentEmbed_ExtensionInstanceHandle instance)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (instance == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "instance is null");
        return CE_ERR_PARAM_INVALID;
    }
    // Copy shared_ptrs under the lock so IPC callbacks can be invoked outside
    // without risking deadlock if the callback re-enters and acquires objectsMutex.
    // clientCb is copied inside the same critical
    // section too - reading it after the unlock is a data race against
    // objectsMutex-held writes to the same sptr field.
    std::vector<std::pair<std::string, OHOS::sptr<IObjectEditorClientCallback>>> callbacksSnapshot;
    {
        std::lock_guard<std::mutex> lock(instance->objectsMutex);
        for (const auto &[objectId, object] : instance->objects) {
            if (object == nullptr) {
                continue;
            }
            callbacksSnapshot.emplace_back(objectId, object->clientCb);
        }
    }
    for (const auto &[objectId, clientCb] : callbacksSnapshot) {
        if (clientCb == nullptr) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object %{private}s clientCb is null", objectId.c_str());
            return CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED;
        }
        auto errCode = clientCb->OnExtensionStopped();
        if (errCode != OHOS::ERR_OK) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT,
                "object %{private}s OnExtensionStopped failed: %{public}d", objectId.c_str(), errCode);
            return CE_ERR_CLIENT_CALLBACK_FAILED;
        }
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_SetSnapshot(ContentEmbed_ObjectHandle object,
    OH_PixelmapNative *pixelmap)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (pixelmap == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "pixelmap is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (object == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "object is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (object->document == nullptr || object->document->oeDocumentInner == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "document is null");
        return CE_ERR_NULL_POINTER;
    }
    std::string snapshotPath = object->document->oeDocumentInner->GetSnapshotPath();
    std::string canonicalFileName;
    if (!SystemUtils::ValidateAndNormalizePath(snapshotPath, canonicalFileName)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "Failed to validate and normalize path");
        return CE_ERR_PARAM_INVALID;
    }
    snapshotPath = canonicalFileName;
    OHOS::Media::ImagePacker imagePacker;
    OHOS::Media::PackOption option;
    option.format = "image/png";
    std::shared_ptr<OHOS::Media::PixelMap> pixelmapPtr = pixelmap->GetInnerPixelmap();
    if (pixelmapPtr == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "pixelmap ptr is null");
        return CE_ERR_NULL_POINTER;
    }
    if (imagePacker.StartPacking(snapshotPath, option)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "packing failed");
        return CE_ERR_IMAGE_PACKER_OPERATION_FAILED;
    }
    if (imagePacker.AddImage(*pixelmapPtr)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "add image failed");
        return CE_ERR_IMAGE_PACKER_OPERATION_FAILED;
    }
    int64_t packedSize = 0;
    if (imagePacker.FinalizePacking(packedSize)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "finish packing failed");
        return CE_ERR_IMAGE_PACKER_OPERATION_FAILED;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_ContextStartSelfUIAbility(
    ContentEmbed_ExtensionContextHandle context, AbilityBase_Want *want)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (context == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (context->isStopping_.load(std::memory_order_acquire)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "extension is stopping");
        return CE_ERR_PARAM_INVALID;
    }
    if (want == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "want is null");
        return CE_ERR_PARAM_INVALID;
    }
    std::shared_ptr<OHOS::AbilityRuntime::ObjectEditorExtensionContext> contextPtr =
        std::static_pointer_cast<OHOS::AbilityRuntime::ObjectEditorExtensionContext>(context->context.lock());
    if (contextPtr == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_NULL_POINTER;
    }
    OHOS::AAFwk::Want innerWant;
    auto result = OHOS::AAFwk::CWantManager::TransformToWant(*want, false, innerWant);
    if (result != ABILITY_BASE_ERROR_CODE_NO_ERROR) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "TransformToWant failed");
        return CE_ERR_PARAM_INVALID;
    }
    HITRACE_METER_FMT(HITRACE_TAG_OHOS, "extension::ContextStartSelfUIAbility");
    auto ret = contextPtr->StartAbility(innerWant);
    if (ret != OHOS::ERR_OK) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "start ability failed:%{public}d", ret);
        return CE_ERR_SYSTEM_ABNORMAL;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_ContextStartSelfUIAbilityWithStartOptions(
    ContentEmbed_ExtensionContextHandle context, AbilityBase_Want *want,
    AbilityRuntime_StartOptions *options)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (context == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (context->isStopping_.load(std::memory_order_acquire)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "extension is stopping");
        return CE_ERR_PARAM_INVALID;
    }
    if (want == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "want is null");
        return CE_ERR_PARAM_INVALID;
    }
    if (options == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "options is null");
        return CE_ERR_PARAM_INVALID;
    }
    std::shared_ptr<OHOS::AbilityRuntime::ObjectEditorExtensionContext> contextPtr =
        std::static_pointer_cast<OHOS::AbilityRuntime::ObjectEditorExtensionContext>(context->context.lock());
    if (contextPtr == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_NULL_POINTER;
    }
    OHOS::AAFwk::Want innerWant;
    auto result = OHOS::AAFwk::CWantManager::TransformToWant(*want, false, innerWant);
    if (result != ABILITY_BASE_ERROR_CODE_NO_ERROR) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "TransformToWant failed");
        return CE_ERR_PARAM_INVALID;
    }
    OHOS::AAFwk::StartOptions startOptions = options->GetInnerStartOptions();
    HITRACE_METER_FMT(HITRACE_TAG_OHOS, "extension::ContextStartSelfUIAbilityWithStartOptions");
    auto ret = contextPtr->StartAbility(innerWant, startOptions);
    if (ret != OHOS::ERR_OK) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "start ability failed:%{public}d", ret);
        return CE_ERR_SYSTEM_ABNORMAL;
    }
    return CE_ERR_OK;
}

ContentEmbed_ErrorCode OH_ContentEmbed_Extension_ContextTerminateAbility(
    ContentEmbed_ExtensionContextHandle context)
{
    OBJECT_EDITOR_LOGD(ObjectEditorDomain::CLIENT_NDK, "in");
    if (ObjectEditorConfig::GetInstance().CheckIsInDlp()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "application is in dlp sandbox");
        return CE_ERR_IN_DLP_SANDBOX;
    }
    if (context == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_PARAM_INVALID;
    }
    // Check if extension is being destroyed (OnStop in progress).
    // If so, the weak_ptr to ObjectEditorExtensionContext is being torn down
    // and lock() would dereference freed/corrupted memory.
    if (context->isStopping_.load(std::memory_order_acquire)) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK,
            "extension is stopping, context terminate rejected");
        return CE_ERR_PARAM_INVALID;
    }
    // Pre-check weak_ptr before lock(): expired() only reads control block use_count,
    // does not construct shared_ptr. More robust than lock() alone for UAF scenarios
    // where context handle points to freed memory.
    auto &weakCtx = context->context;
    if (weakCtx.expired()) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context weak_ptr expired, extension context destroyed");
        return CE_ERR_PARAM_INVALID;
    }
    std::shared_ptr<OHOS::AbilityRuntime::ObjectEditorExtensionContext> contextPtr =
        std::static_pointer_cast<OHOS::AbilityRuntime::ObjectEditorExtensionContext>(weakCtx.lock());
    if (contextPtr == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "context is null");
        return CE_ERR_NULL_POINTER;
    }
    auto ret = contextPtr->TerminateAbility();
    if (ret != OHOS::ERR_OK) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::CLIENT_NDK, "terminate ability failed:%{public}d", ret);
        return CE_ERR_SYSTEM_ABNORMAL;
    }
    return CE_ERR_OK;
}

#ifdef __cplusplus
}
#endif
// LCOV_EXCL_STOP