#pragma once
#include <windows.h>
#include <uiautomation.h>
#include <oleacc.h>
#include <climits>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <vector>

namespace windowSnap {
constexpr UINT readyMessage = WM_APP + 74;
constexpr UINT_PTR queryTimer = 74;

// The full-screen overlay is on top, so ElementFromPoint would return our own
// editor. Descend from the underlying HWND instead. Request geometry only,
// never names, text, values or screenshots from another process.
struct Query {
    HWND owner{}, target{};
    POINT point{};
    RECT desktop{};
    std::vector<RECT> boxes;
    std::atomic<bool> done{false};

    // A list/tree often exposes virtual items only through MSAA. Start on the
    // deepest native pane and follow hit objects without enumerating its data.
    void legacyHit() {
        using Microsoft::WRL::ComPtr;
        ComPtr<IAccessible> current;
        if (FAILED(AccessibleObjectFromWindow(target, OBJID_CLIENT, IID_PPV_ARGS(&current)))) return;
        LONG x = point.x + desktop.left, y = point.y + desktop.top;
        for (int depth = 0; current && depth < 10; ++depth) {
            VARIANT hit{};
            if (current->accHitTest(x,y,&hit) != S_OK) { VariantClear(&hit); break; }
            ComPtr<IAccessible> next;
            if (hit.vt == VT_DISPATCH && hit.pdispVal) {
                hit.pdispVal->QueryInterface(IID_PPV_ARGS(&next));
                VariantClear(&hit);
                if (!next) break;
                hit.vt = VT_I4;
                hit.lVal = CHILDID_SELF;
            } else if (hit.vt != VT_I4) { VariantClear(&hit); break; }
            LONG l=0, t=0, w=0, h=0;
            auto* provider = next ? next.Get() : current.Get();
            if (provider->accLocation(&l,&t,&w,&h,hit) == S_OK && w >= 8 && h >= 8 &&
                l <= x && t <= y && 1LL*l+w > x && 1LL*t+h > y) {
                boxes.push_back({std::max(l,desktop.left)-desktop.left, std::max(t,desktop.top)-desktop.top,
                    LONG(std::min(1LL*l+w,1LL*desktop.right)-desktop.left),
                    LONG(std::min(1LL*t+h,1LL*desktop.bottom)-desktop.top)});
            }
            current = std::move(next);
        }
    }

    void collect() {
        using Microsoft::WRL::ComPtr;
        ComPtr<IUIAutomation2> automation;
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))) return;
        automation->put_ConnectionTimeout(120);
        automation->put_TransactionTimeout(100);
        ComPtr<IUIAutomationCacheRequest> cache;
        if (FAILED(automation->CreateCacheRequest(&cache)) ||
            FAILED(cache->put_TreeScope(TreeScope_Children)) ||
            FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) ||
            FAILED(cache->AddProperty(UIA_IsOffscreenPropertyId))) return;
        ComPtr<IUIAutomationElement> node;
        if (FAILED(automation->ElementFromHandle(target, &node))) return;
        const ULONGLONG until = GetTickCount64() + 90;
        for (int depth = 0; node && depth < 14 && GetTickCount64() < until; ++depth) {
            ComPtr<IUIAutomationElement> cached;
            ComPtr<IUIAutomationElementArray> children;
            int count = 0;
            if (FAILED(node->BuildUpdatedCache(cache.Get(), &cached)) || !cached ||
                FAILED(cached->GetCachedChildren(&children)) || !children || FAILED(children->get_Length(&count))) break;
            ComPtr<IUIAutomationElement> next;
            long long smallest = LLONG_MAX;
            for (int i = 0; i < count && i < 512; ++i) {
                ComPtr<IUIAutomationElement> child;
                RECT r{};
                BOOL offscreen = FALSE;
                if (FAILED(children->GetElement(i, &child)) || !child ||
                    FAILED(child->get_CachedBoundingRectangle(&r)) || !IntersectRect(&r,&r,&desktop) ||
                    (SUCCEEDED(child->get_CachedIsOffscreen(&offscreen)) && offscreen)) continue;
                OffsetRect(&r, -desktop.left, -desktop.top);
                if (!PtInRect(&r,point) || r.right-r.left < 8 || r.bottom-r.top < 8) continue;
                long long area = 1LL*(r.right-r.left)*(r.bottom-r.top);
                if (area < smallest) { next = child; smallest = area; }
                if (boxes.size() < 128) boxes.push_back(r);
            }
            node = std::move(next);
        }
    }

    // No editor pointers cross threads. If a provider stalls, closing or
    // starting a new capture never has to wait for its COM call to return.
    static DWORD WINAPI run(void* context) {
        std::unique_ptr<std::shared_ptr<Query>> holder(static_cast<std::shared_ptr<Query>*>(context));
        Query& q = **holder;
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            try { q.legacyHit(); q.collect(); } catch (...) { q.boxes.clear(); }
            CoUninitialize();
        }
        q.done.store(true, std::memory_order_release);
        PostMessageW(q.owner, readyMessage, 0, 0);
        return 0;
    }
    static std::shared_ptr<Query> start(HWND owner, HWND target, POINT p, RECT desktop) {
        auto q = std::make_shared<Query>();
        q->owner = owner;
        q->target = target;
        q->point = p;
        q->desktop = desktop;
        auto* holder = new std::shared_ptr<Query>(q);
        if (!QueueUserWorkItem(run, holder, WT_EXECUTEDEFAULT)) { delete holder; return {}; }
        return q;
    }
};
} // namespace windowSnap
