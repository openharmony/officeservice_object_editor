/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026-2026. All rights reserved.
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

#include <atomic>
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <memory>
#include <thread>
#include "object_editor_extension_death_recipient.h"
#include "mock_object_editor_service.h"
#include "mock_object_editor_client.h"
#include "mock_i_remote_object.h"
#include "mock_object_editor_manager_stub.h"
#include "object_editor_client.h"
#include "mock_hilog.h"
#include "stub.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace ObjectEditor {

static ContentEmbed_ErrorCode gLastError = CE_ERR_OK;

static void MockErrorFunc(ContentEmbed_ExtensionProxy *proxy, ContentEmbed_ErrorCode error)
{
    gLastError = error;
}

static ExtensionStopReason gStopReason = ExtensionStopReason::UNKNOWN;
static ErrCode gStopReasonRet = ERR_OK;

static void MockQueryExtensionStopReasonSaCleanIdle()
{
    gStopReason = ExtensionStopReason::SA_CLEAN_IDLE;
    gStopReasonRet = ERR_OK;
}

static void MockQueryExtensionStopReasonUnknown()
{
    gStopReason = ExtensionStopReason::UNKNOWN;
    gStopReasonRet = ERR_OK;
}

static void MockQueryExtensionStopReasonProxyStop()
{
    gStopReason = ExtensionStopReason::PROXY_STOP;
    gStopReasonRet = ERR_OK;
}

static void MockQueryExtensionStopReasonFail()
{
    gStopReason = ExtensionStopReason::UNKNOWN;
    gStopReasonRet = ERR_INVALID_VALUE;
}

// Spins inside the user error callback until released, holding the
// recipient's dispatch window (dispatchCount > 0) open deterministically.
static std::atomic<bool> gBlockErrorCallbacks = {false};

static void BlockingErrorFunc(ContentEmbed_ExtensionProxy *proxy, ContentEmbed_ErrorCode error)
{
    while (gBlockErrorCallbacks.load()) {
    }
    gLastError = error;
}

// Poll the ctx dispatch count under its mutex until it reaches expected,
// mirroring how the destroy path itself observes the count.
static void WaitDispatchCount(const std::shared_ptr<ExtensionDeathCtx> &ctx, uint32_t expected)
{
    while (true) {
        std::lock_guard<std::mutex> lock(ctx->mutex);
        if (ctx->dispatchCount >= expected) {
            return;
        }
    }
}

class ObjectEditorExtensionDeathRecipientTest : public testing::Test {
public:
    static void SetUpTestCase();
    static void TearDownTestCase();
    void SetUp();
    void TearDown();
    std::unique_ptr<ObjectEditorExtensionDeathRecipient> recipient_;
    struct ContentEmbed_ExtensionProxy *proxy_;
};

void ObjectEditorExtensionDeathRecipientTest::SetUpTestCase()
{
}

void ObjectEditorExtensionDeathRecipientTest::TearDownTestCase()
{
}

void ObjectEditorExtensionDeathRecipientTest::SetUp()
{
    proxy_ = new ContentEmbed_ExtensionProxy();
    proxy_->objectEditorService = nullptr;
    proxy_->onErrorFunc = MockErrorFunc;
    proxy_->onUpdateFunc = nullptr;
    proxy_->onEditingFinishedFunc = nullptr;
    proxy_->onExtensionStoppedFunc = nullptr;
    proxy_->ceDocument = nullptr;
    proxy_->deathRecipient = nullptr;
    recipient_ = std::make_unique<ObjectEditorExtensionDeathRecipient>(proxy_);
    gLastError = CE_ERR_OK;
}

void ObjectEditorExtensionDeathRecipientTest::TearDown()
{
    // Drop any registry entry the test created for this proxy before the
    // pointer is freed (bug13): keeps the client singleton clean across
    // tests and prevents a recycled address from hitting a stale ctx.
    if (proxy_ != nullptr) {
        ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_);
    }
    if (proxy_ != nullptr) {
        if (proxy_->objectEditorService != nullptr) {
            proxy_->objectEditorService = nullptr;
        }
        delete proxy_;
        proxy_ = nullptr;
    }
    recipient_ = nullptr;
}

/**
 * @tc.name Constructor_001
 * @tc.desc Test constructor method with valid proxy
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, Constructor_001, TestSize.Level1)
{
    struct ContentEmbed_ExtensionProxy *localProxy = new ContentEmbed_ExtensionProxy();
    localProxy->objectEditorService = nullptr;
    localProxy->onErrorFunc = nullptr;
    auto localRecipient = std::make_unique<ObjectEditorExtensionDeathRecipient>(localProxy);
    EXPECT_NE(localRecipient, nullptr);
    delete localProxy;
}

/**
 * @tc.name Constructor_002
 * @tc.desc Test constructor method with nullptr proxy
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, Constructor_002, TestSize.Level1)
{
    auto localRecipient = std::make_unique<ObjectEditorExtensionDeathRecipient>(nullptr);
    EXPECT_NE(localRecipient, nullptr);
}

/**
 * @tc.name OnRemoteDied_001
 * @tc.desc Test OnRemoteDied method with nullptr proxy and nullptr remote
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_001, TestSize.Level1)
{
    recipient_->proxy_ = nullptr;
    const wptr<IRemoteObject> remote = nullptr;
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_OK);
}

/**
 * @tc.name OnRemoteDied_002
 * @tc.desc Test OnRemoteDied method with nullptr objectEditorService
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_002, TestSize.Level1)
{
    recipient_->proxy_ = proxy_;
    proxy_->objectEditorService = nullptr;
    proxy_->onErrorFunc = MockErrorFunc;
    const wptr<IRemoteObject> remote = nullptr;
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_EXTENSION_ABNORMAL_EXIT);
}

/**
 * @tc.name OnRemoteDied_003
 * @tc.desc Test OnRemoteDied method with SA_CLEAN_IDLE stop reason
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_003, TestSize.Level1)
{
    recipient_->proxy_ = proxy_;
    proxy_->objectEditorService = sptr<MockObjectEditorService>::MakeSptr();
    proxy_->onErrorFunc = MockErrorFunc;
    const wptr<IRemoteObject> remote = nullptr;
    Stub stub;
    stub.set(ADDR(&ObjectEditorClient::QueryExtensionStopReason), MockQueryExtensionStopReasonSaCleanIdle);
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_EXTENSION_ABNORMAL_EXIT);
}

/**
 * @tc.name OnRemoteDied_004
 * @tc.desc Test OnRemoteDied method with UNKNOWN stop reason
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_004, TestSize.Level1)
{
    recipient_->proxy_ = proxy_;
    proxy_->objectEditorService = sptr<MockObjectEditorService>::MakeSptr();
    proxy_->onErrorFunc = MockErrorFunc;
    const wptr<IRemoteObject> remote = nullptr;
    Stub stub;
    stub.set(ADDR(&ObjectEditorClient::QueryExtensionStopReason), MockQueryExtensionStopReasonUnknown);
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_EXTENSION_ABNORMAL_EXIT);
}

/**
 * @tc.name OnRemoteDied_005
 * @tc.desc Test OnRemoteDied method with PROXY_STOP stop reason
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_005, TestSize.Level1)
{
    recipient_->proxy_ = proxy_;
    proxy_->objectEditorService = sptr<MockObjectEditorService>::MakeSptr();
    proxy_->onErrorFunc = MockErrorFunc;
    const wptr<IRemoteObject> remote = nullptr;
    Stub stub;
    stub.set(ADDR(&ObjectEditorClient::QueryExtensionStopReason), MockQueryExtensionStopReasonProxyStop);
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_EXTENSION_ABNORMAL_EXIT);
}

/**
 * @tc.name OnRemoteDied_006
 * @tc.desc Test OnRemoteDied method with failed QueryExtensionStopReason
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_006, TestSize.Level1)
{
    recipient_->proxy_ = proxy_;
    proxy_->objectEditorService = sptr<MockObjectEditorService>::MakeSptr();
    proxy_->onErrorFunc = MockErrorFunc;
    const wptr<IRemoteObject> remote = nullptr;
    Stub stub;
    stub.set(ADDR(&ObjectEditorClient::QueryExtensionStopReason), MockQueryExtensionStopReasonFail);
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_EXTENSION_ABNORMAL_EXIT);
}

/**
 * @tc.name OnRemoteDied_007
 * @tc.desc Test OnRemoteDied method with nullptr proxy and valid remote
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_007, TestSize.Level1)
{
    recipient_->proxy_ = nullptr;
    const wptr<IRemoteObject> remote = sptr<MockIRemoteObject>::MakeSptr();
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_OK);
}

/**
 * @tc.name OnRemoteDied_008
 * @tc.desc Test OnRemoteDied bails out after the destroy path invalidated the shared ctx
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, OnRemoteDied_008, TestSize.Level1)
{
    auto ctx = ObjectEditorClient::GetInstance().GetOrCreateExtensionDeathCtx(proxy_);
    recipient_ = std::make_unique<ObjectEditorExtensionDeathRecipient>(proxy_, ctx);
    proxy_->objectEditorService = nullptr;
    proxy_->onErrorFunc = MockErrorFunc;
    ASSERT_TRUE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
    const wptr<IRemoteObject> remote = nullptr;
    recipient_->OnRemoteDied(remote);
    EXPECT_EQ(gLastError, CE_ERR_OK);
}

/**
 * @tc.name PrepareExtensionDeathCtxForDestroy_001
 * @tc.desc Test PrepareExtensionDeathCtxForDestroy on a proxy that never registered a death recipient
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, PrepareExtensionDeathCtxForDestroy_001, TestSize.Level1)
{
    EXPECT_TRUE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
}

/**
 * @tc.name PrepareExtensionDeathCtxForDestroy_002
 * @tc.desc Test destroy preparation is refused while OnRemoteDied is dispatching, succeeds after it exits
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, PrepareExtensionDeathCtxForDestroy_002, TestSize.Level1)
{
    auto ctx = ObjectEditorClient::GetInstance().GetOrCreateExtensionDeathCtx(proxy_);
    recipient_ = std::make_unique<ObjectEditorExtensionDeathRecipient>(proxy_, ctx);
    proxy_->objectEditorService = nullptr;
    proxy_->onErrorFunc = BlockingErrorFunc;
    gBlockErrorCallbacks.store(true);
    std::thread deathThread([this]() {
        const wptr<IRemoteObject> remote = nullptr;
        recipient_->OnRemoteDied(remote);
    });
    WaitDispatchCount(ctx, 1);
    EXPECT_FALSE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
    gBlockErrorCallbacks.store(false);
    deathThread.join();
    EXPECT_EQ(gLastError, CE_ERR_EXTENSION_ABNORMAL_EXIT);
    // Dispatch finished: the retry must invalidate and erase the ctx, and a
    // further call must find no entry left.
    EXPECT_TRUE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
    EXPECT_TRUE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
}

/**
 * @tc.name PrepareExtensionDeathCtxForDestroy_003
 * @tc.desc 200-round stress of concurrent OnRemoteDied dispatches against destroy preparation
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, PrepareExtensionDeathCtxForDestroy_003, TestSize.Level1)
{
    constexpr int STRESS_ROUNDS = 200;
    for (int i = 0; i < STRESS_ROUNDS; ++i) {
        auto ctx = ObjectEditorClient::GetInstance().GetOrCreateExtensionDeathCtx(proxy_);
        recipient_ = std::make_unique<ObjectEditorExtensionDeathRecipient>(proxy_, ctx);
        proxy_->objectEditorService = nullptr;
        proxy_->onErrorFunc = MockErrorFunc;
        gLastError = CE_ERR_OK;
        std::thread deathThread([this]() {
            const wptr<IRemoteObject> remote = nullptr;
            recipient_->OnRemoteDied(remote);
        });
        std::thread prepareThread([this]() {
            // Mirrors the destroy path: refuse while dispatching, retry after.
            while (!ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_)) {
            }
        });
        deathThread.join();
        prepareThread.join();
        // Either interleave is valid: the dispatch delivered the callback, or
        // bailed out after the ctx was invalidated. Either way the dispatch
        // count is back to zero once both threads are joined.
        EXPECT_TRUE(gLastError == CE_ERR_OK || gLastError == CE_ERR_EXTENSION_ABNORMAL_EXIT);
        std::lock_guard<std::mutex> lock(ctx->mutex);
        EXPECT_EQ(ctx->dispatchCount, 0U);
    }
}

/**
 * @tc.name ExtensionDeathCtxShared_001
 * @tc.desc Test one shared ctx per proxy: two recipients (re-registration) dispatching keep destroy refused
 * @tc.type FUNC
 */
HWTEST_F(ObjectEditorExtensionDeathRecipientTest, ExtensionDeathCtxShared_001, TestSize.Level1)
{
    auto ctxA = ObjectEditorClient::GetInstance().GetOrCreateExtensionDeathCtx(proxy_);
    auto ctxB = ObjectEditorClient::GetInstance().GetOrCreateExtensionDeathCtx(proxy_);
    EXPECT_EQ(ctxA.get(), ctxB.get());
    auto first = std::make_unique<ObjectEditorExtensionDeathRecipient>(proxy_, ctxA);
    auto second = std::make_unique<ObjectEditorExtensionDeathRecipient>(proxy_, ctxB);
    proxy_->objectEditorService = nullptr;
    proxy_->onErrorFunc = BlockingErrorFunc;
    gBlockErrorCallbacks.store(true);
    std::thread firstThread([&first]() {
        const wptr<IRemoteObject> remote = nullptr;
        first->OnRemoteDied(remote);
    });
    std::thread secondThread([&second]() {
        const wptr<IRemoteObject> remote = nullptr;
        second->OnRemoteDied(remote);
    });
    WaitDispatchCount(ctxA, 2);
    EXPECT_FALSE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
    gBlockErrorCallbacks.store(false);
    firstThread.join();
    secondThread.join();
    EXPECT_TRUE(ObjectEditorClient::GetInstance().PrepareExtensionDeathCtxForDestroy(proxy_));
}

} // namespace ObjectEditor
} // namespace OHOS