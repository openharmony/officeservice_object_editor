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

#include <filesystem>
#include <fstream>

#include "want.h"
#include "ability_manager_client.h"

#include "hilog_object_editor.h"
#include "object_editor_config.h"
#include "object_editor_package.h"
#include "user_mgr.h"

namespace OHOS {
namespace ObjectEditor {
namespace {
constexpr const char* WANT_ACTION = "ohos.want.action.viewData";
constexpr const char* SHOW_DEFAULT_PICKER = "ability.params.showDefaultPicker";
constexpr int32_t ILLEGAL_REQUEST_CODE = -1;
}
// LCOV_EXCL_START
namespace fs = std::filesystem;
ObjectEditorPackage::ObjectEditorPackage()
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "constructor");
}

ObjectEditorPackage::~ObjectEditorPackage()
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "destructor");
    std::shared_ptr<FileWatcher> watcherToStop;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        watcherToStop = watcher_;
        watcher_ = nullptr;
    }
    if (watcherToStop != nullptr) {
        watcherToStop->Stop();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (clientCb_ != nullptr) {
            clientCb_->OnStopEdit(true);
        }
    }
}

ErrCode ObjectEditorPackage::GetSnapshot(const std::string &documentId)
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "package");
    return ObjectorEditorExtensionErrCode::EXTENSION_CAPABILITY_NOT_SUPPORT;
}

ErrCode ObjectEditorPackage::DoEdit(const std::string &documentId)
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "package");
    std::string fileUri;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (document_ == nullptr) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "document is null");
            return ERR_INVALID_VALUE;
        }
        if (document_->GetLinking()) {
            OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "handle linking");
            if (!document_->GetNativeFileUri().has_value()) {
                OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "document native file uri is null");
                return ERR_INVALID_VALUE;
            }
            fileUri = document_->GetNativeFileUri().value();
        } else {
            if (packageData_ == nullptr) {
                OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "packageData is null");
                return ERR_INVALID_VALUE;
            }
            std::string filepath = packageData_->GetFilePath();
            watcher_ = std::make_shared<FileWatcher>(filepath,
                [this](uint32_t mask, const std::string &watchedPath) { OnWatchedFileChanged(mask, watchedPath); });
            if (watcher_ == nullptr) {
                OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "watcher is null");
                return ERR_INVALID_VALUE;
            }
            if (!watcher_->Start()) {
                OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "watcher start failed");
                watcher_.reset();
                return ERR_INVALID_VALUE;
            }
            fileUri = SystemUtils::GetUriFromPath(filepath);
        }
    }
    // OpenFile issues the StartAbility binder call to AMS: run it outside
    // mutex_ so the long IPC does not block every other package IPC method
    // on this instance (same lock-held-IPC family as the watcher callback).
    return OpenFile(fileUri);
}

void ObjectEditorPackage::OnWatchedFileChanged(uint32_t mask, const std::string &watchedPath)
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "file mask:%{public}d, path:%{private}s",
        mask, watchedPath.c_str());
    // Snapshot under mutex_ only (constitution 4): SaveData/LoadFromFile are
    // long file and stream operations, and OnUpdate is a synchronous binder
    // callback -- all must run outside the lock, otherwise every package IPC
    // method blocks on the IO and a client re-entering Close from OnUpdate
    // deadlocks on this non-recursive mutex_. Close and the destructor join
    // this watcher thread before destroying members, and the strong-reference
    // copies keep the snapshot targets alive for the whole lock-free section.
    std::shared_ptr<PackageData> packageData;
    std::shared_ptr<ObjectEditorDocument> document;
    sptr<IObjectEditorClientCallback> clientCb;
    {
        std::lock_guard<std::mutex> cbLock(mutex_);
        packageData = packageData_;
        document = document_;
        clientCb = clientCb_;
    }
    if (packageData == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "lambda packageData is null");
        return;
    }
    packageData->SaveData();
    if (clientCb != nullptr && document != nullptr) {
        auto newDocument = ObjectEditorDocument::LoadFromFile(document->GetTmpFilePath());
        if (newDocument == nullptr) {
            OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "load document failed");
            return;
        }
        newDocument->SetDocumentId(document->GetDocumentId());
        if (document->GetTmpFileUri().has_value()) {
            newDocument->SetTmpFileUri(document->GetTmpFileUri().value());
        }
        clientCb->OnUpdate(newDocument);
    }
}

ErrCode ObjectEditorPackage::GetEditStatus(const std::string &documentId, bool *isEditing, bool *isModified)
{
    if (isEditing == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "isEditing is null");
        return ERR_INVALID_VALUE;
    }
    bool editingSnapshot = isEditing_.load();
    *isEditing = editingSnapshot;
    if (isModified != nullptr) {
        *isModified = true;
    }
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "isEditing:%{public}d", editingSnapshot);
    return ERR_OK;
}

ErrCode ObjectEditorPackage::GetExtensionEditStatus(bool &isEditing)
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "package");
    isEditing = isEditing_.load();
    return ERR_OK;
}

ErrCode ObjectEditorPackage::GetCapability(const std::string &documentId, uint32_t *bitmask)
{
    if (bitmask == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "bitmask is null");
        return ERR_INVALID_VALUE;
    }
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "package");
    *bitmask = ContentEmbed_CapabilityCode::CE_CAPABILITY_SUPPORT_DO_EDIT;
    return ERR_OK;
}

ErrCode ObjectEditorPackage::Close(const std::string &documentId, bool &isAllObjectsRemoved,
    [[maybe_unused]] uint32_t callerTokenId)
{
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "package");
    std::shared_ptr<FileWatcher> watcherToStop;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        watcherToStop = watcher_;
        watcher_ = nullptr;
    }
    if (watcherToStop != nullptr) {
        watcherToStop->Stop();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    isAllObjectsRemoved = true;
    return ERR_OK;
}

ErrCode ObjectEditorPackage::Initial(std::unique_ptr<ObjectEditorDocument> document,
    const sptr<IObjectEditorClientCallback> &clientCb, [[maybe_unused]] uint32_t callerTokenId)
{
    if (document == nullptr || clientCb == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "document or clientCb is null");
        return ERR_INVALID_VALUE;
    }
    document->RestoreStorage();
    document->FlushOEid();
    std::lock_guard<std::mutex> lock(mutex_);
    document_ = std::move(document);
    clientCb_ = clientCb;
    if (document_ == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "document is null");
        return ERR_INVALID_VALUE;
    }
    if (document_->GetLinking()) {
        OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "document is linking");
        return ERR_OK;
    }
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "type:%{public}d", document_->GetOperateType());
    if (document_->GetOperateType() == OperateType::CREATE_BY_FILE) {
        packageData_ = PackageData::CreateByDocument(document_);
    } else {
        packageData_ = PackageData::LoadFromDocument(document_);
    }
    if (packageData_ == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "packageData is null");
        return ERR_INVALID_VALUE;
    }
    if (document_->GetOperateType() == OperateType::CREATE_BY_FILE) {
        auto newDocument = ObjectEditorDocument::CreateByFile(document_->GetOriFilePath());
        if (newDocument == nullptr) {
            OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "create document by file failed");
            return ERR_INVALID_VALUE;
        }
        newDocument->SetOEid(PACKAGE_OEID);
        if (document_->GetNativeFileUri().has_value()) {
            newDocument->SetNativeFileUri(document_->GetNativeFileUri().value());
        }
        newDocument->SetDocumentId(document_->GetDocumentId());
        if (document_->GetTmpFileUri().has_value()) {
            newDocument->SetTmpFileUri(document_->GetTmpFileUri().value());
        }
        newDocument->SetSnapshotUri(document_->GetSnapshotUri());
        clientCb_->OnUpdate(newDocument);
    }
    return ERR_OK;
}

ErrCode ObjectEditorPackage::OpenFile(const std::string &fileUri)
{
    AAFwk::Want want;
    want.SetAction(WANT_ACTION);
    want.SetUri(fileUri);
#ifndef IS_EMULATOR
    int32_t flags = AAFwk::Want::FLAG_AUTH_READ_URI_PERMISSION | AAFwk::Want::FLAG_AUTH_WRITE_URI_PERMISSION;
    want.SetFlags(flags);
#endif
    want.SetParam(SHOW_DEFAULT_PICKER, true);
    auto callerToken = GetRemoteObject();
    if (callerToken == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "callerToken is null");
    }
    auto abilityManagerClient = AAFwk::AbilityManagerClient::GetInstance();
    if (abilityManagerClient == nullptr) {
        OBJECT_EDITOR_LOGE(ObjectEditorDomain::PACKAGE, "abilityManagerClient is null");
        return ObjectEditorManagerErrCode::SA_DISCONNECT_ABILITY_FAILED;
    }
    auto ret = abilityManagerClient->StartAbility(want, callerToken, ILLEGAL_REQUEST_CODE,
        UserMgr::GetInstance().GetUserId());
    OBJECT_EDITOR_LOGI(ObjectEditorDomain::PACKAGE, "StartAbility result: %{public}d", ret);
    if (ret == ERR_OK) {
        isEditing_.store(true);
    }
    return ret;
}
// LCOV_EXCL_STOP
} // namespace ObjectEditor
} // namespace OHOS
