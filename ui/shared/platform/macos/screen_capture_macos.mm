// macOS screen capture backend for tk::ScreenCapture.
// Uses ScreenCaptureKit (macOS 12.3+) for monitor and window capture.
// Requests screen recording permission via CGPreflightScreenCaptureAccess /
// CGRequestScreenCaptureAccess before starting.
// Frames arrive as NV12 CVPixelBuffers and are deinterleaved to I420.
#include "platform/screen_capture.h"
#include "tk/i18n.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// SCStreamOutput delegate
// ---------------------------------------------------------------------------
API_AVAILABLE(macos(12.3))
@interface TKScreenStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate>
{
@public
    tk::ScreenCapture::FrameCallback callback_;
    // Run when the stream ends by itself (menu bar "Stop sharing", window
    // closed); cleared by a stop we asked for.
    std::function<void()> stopped_;
@public
    std::mutex mu_;
}
- (void)setCallback:(tk::ScreenCapture::FrameCallback)cb;
- (void)setStopped:(std::function<void()>)stopped;
@end

API_AVAILABLE(macos(12.3))
@implementation TKScreenStreamOutput

- (void)setCallback:(tk::ScreenCapture::FrameCallback)cb
{
    std::lock_guard<std::mutex> lk(mu_);
    callback_ = std::move(cb);
}

- (void)setStopped:(std::function<void()>)stopped
{
    std::lock_guard<std::mutex> lk(mu_);
    stopped_ = std::move(stopped);
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error
{
    std::function<void()> stopped;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopped = std::move(stopped_);
        stopped_ = nullptr;
    }
    if (stopped)
    {
        stopped();
    }
}

- (void)stream:(SCStream*)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type
{
    if (type != SCStreamOutputTypeScreen)
    {
        return;
    }

    CVImageBufferRef img = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!img)
    {
        return;
    }

    CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);

    const OSType fmt = CVPixelBufferGetPixelFormatType(img);
    const auto w = static_cast<std::uint32_t>(CVPixelBufferGetWidth(img));
    const auto h = static_cast<std::uint32_t>(CVPixelBufferGetHeight(img));
    const std::uint32_t w_uv = (w + 1) / 2;
    const std::uint32_t h_uv = (h + 1) / 2;

    // Held while the callback runs, so clearing it in stop() waits for a
    // frame in flight.
    std::lock_guard<std::mutex> lk(mu_);
    const auto& cb = callback_;

    if (cb && (fmt == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
               fmt == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange))
    {
        // NV12: Y plane + interleaved UV plane → I420
        const auto* y_src =
            static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(img, 0));
        const auto* uv_src =
            static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(img, 1));
        const auto stride_y = CVPixelBufferGetBytesPerRowOfPlane(img, 0);
        const auto stride_uv = CVPixelBufferGetBytesPerRowOfPlane(img, 1);

        std::vector<std::uint8_t> i420(w * h + 2 * w_uv * h_uv);
        std::uint8_t* dst_y = i420.data();
        std::uint8_t* dst_u = dst_y + w * h;
        std::uint8_t* dst_v = dst_u + w_uv * h_uv;

        // Copy Y plane (de-stride)
        for (std::uint32_t row = 0; row < h; ++row)
        {
            std::memcpy(dst_y + row * w, y_src + row * stride_y, w);
        }

        // Deinterleave UV
        for (std::uint32_t row = 0; row < h_uv; ++row)
        {
            const std::uint8_t* uv = uv_src + row * stride_uv;
            std::uint8_t* u = dst_u + row * w_uv;
            std::uint8_t* v = dst_v + row * w_uv;
            for (std::uint32_t col = 0; col < w_uv; ++col)
            {
                u[col] = uv[col * 2];
                v[col] = uv[col * 2 + 1];
            }
        }

        tk::ScreenCapture::Frame f;
        f.y = dst_y;
        f.u = dst_u;
        f.v = dst_v;
        f.width = w;
        f.height = h;
        f.stride_y = w;
        f.stride_u = w_uv;
        f.stride_v = w_uv;
        CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
        cb(f);
        return;
    }

    CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
}

@end

// ---------------------------------------------------------------------------
// C++ capture class
// ---------------------------------------------------------------------------
namespace
{

class API_AVAILABLE(macos(12.3)) ScreenCaptureMacOS : public tk::ScreenCapture
{
public:
    ~ScreenCaptureMacOS() override
    {
        stop();
    }

    std::vector<tk::ScreenSource> enumerate_sources() override
    {
        // Shared with the block: it may complete after the wait has given up.
        auto out = std::make_shared<std::vector<tk::ScreenSource>>();
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [SCShareableContent
            getShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* err) {
                if (content && !err)
                {
                    for (SCDisplay* d in content.displays)
                    {
                        std::string id = "display:" + std::to_string(d.displayID);
                        out->push_back(
                            {id, tk::trf(tk::tr("Display {0}"), {std::to_string(out->size() + 1)}),
                             false});
                    }
                    for (SCWindow* w in content.windows)
                    {
                        if (!w.isOnScreen || w.title.length == 0)
                        {
                            continue;
                        }
                        std::string id = "window:" + std::to_string(w.windowID);
                        std::string name(w.title.UTF8String ? w.title.UTF8String : "");
                        out->push_back({id, name, true});
                    }
                }
                dispatch_semaphore_signal(sem);
            }];
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0)
        {
            return {};
        }
        return std::move(*out);
    }

    void set_source(const std::string& source_id) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        source_id_ = source_id;
    }

    void set_callback(tk::ScreenCapture::FrameCallback cb) override
    {
        if (output_)
        {
            [output_ setCallback:std::move(cb)];
        }
        else
        {
            std::lock_guard<std::mutex> lk(mu_);
            pending_cb_ = std::move(cb);
        }
    }

    void start() override
    {
        if (running_)
        {
            return;
        }

        // Check/request permission.
        if (!CGPreflightScreenCaptureAccess())
        {
            CGRequestScreenCaptureAccess();
            if (!CGPreflightScreenCaptureAccess())
            {
                // Granted only after a restart the first time, so nothing is captured.
                report_failure_();
                return;
            }
        }

        std::string sid;
        tk::ScreenCapture::FrameCallback cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            sid = source_id_;
            cb = std::move(pending_cb_);
        }

        output_ = [[TKScreenStreamOutput alloc] init];
        [output_ setStopped:on_failure_];
        if (cb)
        {
            [output_ setCallback:std::move(cb)];
        }

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block TKScreenStreamOutput* out = output_;
        __block bool ok = false;
        __block SCStream* strm = nil;
        auto abandoned = std::make_shared<std::atomic<bool>>(false);

        [SCShareableContent
            getShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* err) {
                if (!content || err)
                {
                    dispatch_semaphore_signal(sem);
                    return;
                }

                // Pick filter target.
                SCContentFilter* filter = nil;
                if (sid.rfind("window:", 0) == 0)
                {
                    uint32_t wid = 0;
                    try
                    {
                        wid = static_cast<uint32_t>(std::stoul(sid.substr(7)));
                    }
                    catch (...)
                    {
                    }
                    for (SCWindow* w in content.windows)
                    {
                        if (w.windowID == wid)
                        {
                            filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:w];
                            break;
                        }
                    }
                    if (!filter)
                    {
                        // Never share a whole display in place of a window.
                        dispatch_semaphore_signal(sem);
                        return;
                    }
                }
                if (!filter && content.displays.count > 0)
                {
                    SCDisplay* target = content.displays.firstObject;
                    if (sid.rfind("display:", 0) == 0)
                    {
                        uint32_t did = 0;
                        try
                        {
                            did = static_cast<uint32_t>(std::stoul(sid.substr(8)));
                        }
                        catch (...)
                        {
                        }
                        for (SCDisplay* d in content.displays)
                        {
                            if (d.displayID == did)
                            {
                                target = d;
                                break;
                            }
                        }
                    }
                    filter = [[SCContentFilter alloc] initWithDisplay:target excludingWindows:@[]];
                }
                if (!filter)
                {
                    dispatch_semaphore_signal(sem);
                    return;
                }

                SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
                cfg.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
                cfg.minimumFrameInterval = CMTimeMake(1, 15); // 15 fps
                cfg.showsCursor = YES;

                strm = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:out];
                NSError* addErr = nil;
                [strm addStreamOutput:out
                                  type:SCStreamOutputTypeScreen
                    sampleHandlerQueue:dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0)
                                 error:&addErr];
                if (addErr)
                {
                    dispatch_semaphore_signal(sem);
                    return;
                }

                [strm startCaptureWithCompletionHandler:^(NSError* startErr) {
                    ok = (startErr == nil);
                    if (ok && abandoned->load())
                    {
                        // start() gave up: nothing else would ever stop it.
                        [strm stopCaptureWithCompletionHandler:^(NSError*){
                        }];
                    }
                    dispatch_semaphore_signal(sem);
                }];
            }];

        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
        if (ok)
        {
            stream_ = strm;
            running_ = true;
        }
        else
        {
            abandoned->store(true);
            output_ = nil;
            report_failure_();
        }
    }

    void stop() override
    {
        if (!running_)
        {
            return;
        }
        running_ = false;
        [output_ setStopped:nullptr];
        [output_ setCallback:{}]; // no frames after stop() returns
        SCStream* s = stream_;
        stream_ = nil;
        if (s)
        {
            [s stopCaptureWithCompletionHandler:^(NSError*){
            }];
        }
        output_ = nil;
    }

    bool capture_thumbnail(const std::string& source_id, std::vector<std::uint8_t>& out_rgba,
                           std::uint32_t& out_w, std::uint32_t& out_h) override
    {
        if (@available(macOS 14.0, *))
        {
            return capture_thumbnail_impl_(source_id, out_rgba, out_w, out_h);
        }
        return false; // SCScreenshotManager requires macOS 14+; tile stays a placeholder.
    }

private:
    // Split out of capture_thumbnail() so the @available-gated body can use
    // SCScreenshotManager without the whole class needing a 14.0 availability
    // annotation (the class itself is only marked available(macos(12.3))).
    //
    // Two sequential semaphore waits — NOT nested — because ScreenCaptureKit
    // delivers both getShareableContent and captureImage completions on the
    // same private serial queue. Blocking inside the first completion handler
    // while waiting for the second one deadlocks that queue; the inner wait
    // always times out and result_image stays nil.
    API_AVAILABLE(macos(14.0))
    bool capture_thumbnail_impl_(const std::string& source_id, std::vector<std::uint8_t>& out_rgba,
                                 std::uint32_t& out_w, std::uint32_t& out_h)
    {
        // A copy: a block that outlives its wait must not read a reference.
        const std::string sid = source_id;

        // Step 1: resolve source_id → SCContentFilter (wait is outside the block).
        __block SCContentFilter* filter = nil;
        {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [SCShareableContent getShareableContentWithCompletionHandler:^(
                                    SCShareableContent* content, NSError* err) {
                if (content && !err)
                {
                    if (sid.rfind("window:", 0) == 0)
                    {
                        uint32_t wid = 0;
                        try
                        {
                            wid = static_cast<uint32_t>(std::stoul(sid.substr(7)));
                        }
                        catch (...)
                        {
                        }
                        for (SCWindow* w in content.windows)
                        {
                            if (w.windowID == wid)
                            {
                                filter =
                                    [[SCContentFilter alloc] initWithDesktopIndependentWindow:w];
                                break;
                            }
                        }
                    }
                    if (!filter && sid.rfind("window:", 0) != 0 && content.displays.count > 0)
                    {
                        SCDisplay* target = content.displays.firstObject;
                        if (sid.rfind("display:", 0) == 0)
                        {
                            uint32_t did = 0;
                            try
                            {
                                did = static_cast<uint32_t>(std::stoul(sid.substr(8)));
                            }
                            catch (...)
                            {
                            }
                            for (SCDisplay* d in content.displays)
                            {
                                if (d.displayID == did)
                                {
                                    target = d;
                                    break;
                                }
                            }
                        }
                        filter = [[SCContentFilter alloc] initWithDisplay:target
                                                         excludingWindows:@[]];
                    }
                }
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
        }

        if (!filter)
        {
            return false;
        }

        // Step 2: one-shot screenshot. Semaphore wait is outside the block so
        // SCScreenshotManager's completion can run freely on the SCKit queue.
        __block CGImageRef result_image = nil;
        {
            SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
            cfg.showsCursor = NO;

            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [SCScreenshotManager captureImageWithFilter:filter
                                          configuration:cfg
                                      completionHandler:^(CGImageRef image, NSError* shotErr) {
                                          if (image && !shotErr)
                                          {
                                              CGImageRetain(image);
                                              result_image = image;
                                          }
                                          dispatch_semaphore_signal(sem);
                                      }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
        }

        if (!result_image)
        {
            return false;
        }

        const std::size_t w = CGImageGetWidth(result_image);
        const std::size_t h = CGImageGetHeight(result_image);
        if (w == 0 || h == 0)
        {
            CGImageRelease(result_image);
            return false;
        }

        // Draw into a plain RGBA8888 bitmap context — create_image_rgba wants
        // straight (non-premultiplied-BGRA) RGBA byte order.
        out_rgba.assign(w * h * 4, 0);
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate(out_rgba.data(), w, h, 8, w * 4, cs,
                                                 (uint32_t)kCGImageAlphaPremultipliedLast |
                                                     kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (!ctx)
        {
            CGImageRelease(result_image);
            return false;
        }
        CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), result_image);
        CGContextRelease(ctx);
        CGImageRelease(result_image);

        out_w = static_cast<std::uint32_t>(w);
        out_h = static_cast<std::uint32_t>(h);
        return true;
    }

    bool running_ = false;
    SCStream* stream_ = nil;
    TKScreenStreamOutput* output_ = nil;
    std::mutex mu_;
    std::string source_id_;
    tk::ScreenCapture::FrameCallback pending_cb_;
};

} // namespace

namespace tk
{

std::unique_ptr<ScreenCapture> make_screen_capture_macos()
{
    if (@available(macOS 12.3, *))
    {
        return std::make_unique<ScreenCaptureMacOS>();
    }
    return nullptr;
}

} // namespace tk
