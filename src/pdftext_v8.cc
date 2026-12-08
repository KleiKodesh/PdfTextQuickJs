// PdfTextQuickJs, V8 engine: drives the host's pdf.js in a V8 isolate. Same C ABI as src/pdftext.c (include/pdftext.h),
// same compiled-in JS (js/gen/polyfills.js, js/extract.mjs), same virtual-clock event loop.
#define PDFTEXT_BUILD
#include "pdftext.h"

#include <libplatform/libplatform.h>
#include <v8.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#ifdef _WIN32
#  include <windows.h>
#endif

#define PDFTEXT_VERSION "2.0.0"

extern "C" {
extern const char pdftext_polyfills_js[];
extern const size_t pdftext_polyfills_js_len;
extern const char pdftext_extract_mjs[];
extern const size_t pdftext_extract_mjs_len;
}

using namespace v8;

namespace {

std::once_flag g_init_once;
std::unique_ptr<Platform> g_platform;

void InitV8()
{
    std::call_once(g_init_once, [] {
        // single-threaded GC helpers are enough per isolate; the host runs several extractors on its own threads
        V8::SetFlagsFromString("--single-threaded-gc --no-expose-wasm");
        g_platform = platform::NewDefaultPlatform(0, platform::IdleTaskSupport::kDisabled);
        V8::InitializePlatform(g_platform.get());
        V8::Initialize();
    });
}

std::string ReadFile(const char *path, bool *ok)
{
    *ok = false;
    FILE *f = nullptr;
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w.data(), n);
    f = _wfopen(w.c_str(), L"rb");
#else
    f = fopen(path, "rb");
#endif
    if (!f) return {};
    std::string s;
    if (fseek(f, 0, SEEK_END) == 0) {
        long len = ftell(f);
        if (len >= 0 && fseek(f, 0, SEEK_SET) == 0) {
            s.resize(static_cast<size_t>(len));
            *ok = fread(s.data(), 1, s.size(), f) == s.size();
        }
    }
    fclose(f);
    return s;
}

} // namespace

struct pdftext_extractor {
    Isolate *isolate = nullptr;
    ArrayBuffer::Allocator *allocator = nullptr;
    Global<Context> context;
    Global<Function> extract_fn;
    Global<Module> main_module, worker_module;
    std::string main_path, worker_path;
    std::string error;
    std::atomic<bool> cancel{false};
    std::atomic<bool> running{false};
    bool broken = false;
    bool out_of_memory = false;
    size_t heap_limit = 0;
    size_t max_stack = 0;
};

namespace {

void SetError(pdftext_extractor *ex, const std::string &s) { ex->error = s; }

std::string ToUtf8(Isolate *isolate, Local<Value> v)
{
    if (v.IsEmpty()) return {};
    String::Utf8Value u(isolate, v);
    return *u ? std::string(*u, static_cast<size_t>(u.length())) : std::string();
}

// The thread's own stack limit for this call (calls may move between threads).
void UpdateStackLimit(pdftext_extractor *ex)
{
    if (!ex->max_stack) return;
    char here;
    uintptr_t limit = reinterpret_cast<uintptr_t>(&here) - ex->max_stack;
    ex->isolate->SetStackLimit(limit);
}

// "where: Name: message\nstack"; termination (cancel / OOM) and stack overflow mark the extractor broken.
void SetErrorFromTryCatch(pdftext_extractor *ex, TryCatch &tc, const char *where)
{
    Isolate *isolate = ex->isolate;
    if (tc.HasTerminated() || isolate->IsExecutionTerminating()) {
        ex->broken = true;
        SetError(ex, std::string(where) + (ex->out_of_memory ? ": out of memory" : ex->cancel ? ": cancelled" : ": terminated"));
        return;
    }
    std::string msg = tc.HasCaught() ? ToUtf8(isolate, tc.Exception()) : "unknown JS exception";
    if (msg.find("Maximum call stack size exceeded") != std::string::npos) ex->broken = true;
    std::string out = std::string(where) + ": " + msg;
    Local<Value> stack;
    if (tc.HasCaught() && tc.StackTrace(isolate->GetCurrentContext()).ToLocal(&stack) && stack->IsString())
        out += "\n" + ToUtf8(isolate, stack);
    SetError(ex, out);
}

void SetErrorFromValue(pdftext_extractor *ex, Local<Value> v, const char *where)
{
    Isolate *isolate = ex->isolate;
    std::string out = std::string(where) + ": " + ToUtf8(isolate, v);
    if (v->IsObject()) {
        Local<Value> stack;
        if (v.As<Object>()->Get(isolate->GetCurrentContext(), String::NewFromUtf8Literal(isolate, "stack")).ToLocal(&stack) && stack->IsString())
            out += "\n" + ToUtf8(isolate, stack);
    }
    SetError(ex, out);
}

int FailCode(pdftext_extractor *ex)
{
    if (ex->cancel) { ex->broken = true; return PDFTEXT_CANCELLED; }
    return ex->broken ? PDFTEXT_BROKEN : PDFTEXT_ERROR;
}

pdftext_extractor *FromIsolate(Isolate *isolate) { return static_cast<pdftext_extractor *>(isolate->GetData(0)); }

// Past the heap limit: stop the script and give V8 room to unwind instead of a fatal OOM.
size_t NearHeapLimit(void *data, size_t current, size_t initial)
{
    auto *ex = static_cast<pdftext_extractor *>(data);
    ex->out_of_memory = true;
    ex->broken = true;
    ex->isolate->TerminateExecution();
    (void)initial;
    return current + 256u * 1024 * 1024;
}

void JsCancelled(const FunctionCallbackInfo<Value> &info)
{
    pdftext_extractor *ex = FromIsolate(info.GetIsolate());
    info.GetReturnValue().Set(ex && ex->cancel.load());
}

MaybeLocal<Module> CompileModule(pdftext_extractor *ex, const char *name, const std::string &src)
{
    Isolate *isolate = ex->isolate;
    Local<String> source_text, resource;
    if (!String::NewFromUtf8(isolate, src.data(), NewStringType::kNormal, static_cast<int>(src.size())).ToLocal(&source_text)) return {};
    resource = String::NewFromUtf8(isolate, name).ToLocalChecked();
    ScriptOrigin origin(resource, 0, 0, false, -1, Local<Value>(), false, false, true);
    ScriptCompiler::Source source(source_text, origin);
    return ScriptCompiler::CompileModule(isolate, &source);
}

// The only importable modules: the host's two pdf.js files.
MaybeLocal<Module> ResolveModule(Local<Context> context, Local<String> specifier, Local<FixedArray>, Local<Module>)
{
    Isolate *isolate = context->GetIsolate();
    pdftext_extractor *ex = FromIsolate(isolate);
    std::string name = ToUtf8(isolate, specifier);
    Global<Module> *slot = nullptr;
    const std::string *path = nullptr;
    if (name == "pdfjs:main") { slot = &ex->main_module; path = &ex->main_path; }
    else if (name == "pdfjs:worker") { slot = &ex->worker_module; path = &ex->worker_path; }
    if (!slot) {
        isolate->ThrowException(Exception::ReferenceError(String::NewFromUtf8(isolate,
            ("module '" + name + "' is not available (only pdfjs:main and pdfjs:worker)").c_str()).ToLocalChecked()));
        return {};
    }
    if (!slot->IsEmpty()) return slot->Get(isolate);
    bool ok = false;
    std::string src = ReadFile(path->c_str(), &ok);
    if (!ok) {
        isolate->ThrowException(Exception::ReferenceError(String::NewFromUtf8(isolate,
            ("cannot read " + name + " (" + *path + ")").c_str()).ToLocalChecked()));
        return {};
    }
    Local<Module> m;
    if (!CompileModule(ex, name.c_str(), src).ToLocal(&m)) return {};
    slot->Reset(isolate, m);
    return m;
}

// Runs promise jobs, then the virtual timers, until the promise settles. 0 when settled (the caller reads it).
int Drive(pdftext_extractor *ex, Local<Promise> promise, const char *where)
{
    Isolate *isolate = ex->isolate;
    Local<Context> context = isolate->GetCurrentContext();
    Local<Value> rt;
    if (!context->Global()->Get(context, String::NewFromUtf8Literal(isolate, "__pdftext_runTimer")).ToLocal(&rt) || !rt->IsFunction()) {
        SetError(ex, std::string(where) + ": polyfills missing (__pdftext_runTimer)");
        return PDFTEXT_ERROR;
    }
    Local<Function> run_timer = rt.As<Function>();
    for (;;) {
        TryCatch tc(isolate);
        isolate->PerformMicrotaskCheckpoint();
        if (tc.HasTerminated() || isolate->IsExecutionTerminating() || ex->broken) {
            SetErrorFromTryCatch(ex, tc, where);
            ex->broken = true;
            return FailCode(ex);
        }
        if (ex->cancel) { SetError(ex, std::string(where) + ": cancelled"); ex->broken = true; return PDFTEXT_CANCELLED; }
        if (promise->State() != Promise::kPending) return 0;
        Local<Value> ran;
        if (!run_timer->Call(context, Undefined(isolate), 0, nullptr).ToLocal(&ran)) {
            SetErrorFromTryCatch(ex, tc, where);
            return FailCode(ex);
        }
        if (!ran->BooleanValue(isolate)) {
            isolate->PerformMicrotaskCheckpoint();
            if (promise->State() != Promise::kPending) return 0;
            SetError(ex, std::string(where) + ": stalled (promise pending, no jobs, no timers)");
            return PDFTEXT_ERROR;
        }
    }
}

// Drops what an earlier failed extraction left: pending jobs and timers.
void Drain(pdftext_extractor *ex)
{
    Isolate *isolate = ex->isolate;
    Local<Context> context = isolate->GetCurrentContext();
    TryCatch tc(isolate);
    isolate->PerformMicrotaskCheckpoint();
    Local<Value> clear;
    if (context->Global()->Get(context, String::NewFromUtf8Literal(isolate, "__pdftext_clearTimers")).ToLocal(&clear) && clear->IsFunction())
        (void)clear.As<Function>()->Call(context, Undefined(isolate), 0, nullptr);
}

// One call's scope: the isolate locked and entered on this thread, its stack limit set, the context entered.
struct CallScope {
    Locker locker;
    Isolate::Scope isolate_scope;
    HandleScope handles;
    Local<Context> context;
    Context::Scope context_scope;
    pdftext_extractor *ex;
    explicit CallScope(pdftext_extractor *e)
        : locker(e->isolate), isolate_scope(e->isolate), handles(e->isolate),
          context(e->context.Get(e->isolate)), context_scope(context), ex(e)
    {
        UpdateStackLimit(e);
        e->running = true;
    }
    ~CallScope() { ex->running = false; }
};

} // namespace

extern "C" {

PDFTEXT_API pdftext_extractor *pdftext_create(size_t memory_limit_bytes, size_t max_stack_bytes)
{
    InitV8();
    auto *ex = new (std::nothrow) pdftext_extractor();
    if (!ex) return nullptr;
    ex->allocator = ArrayBuffer::Allocator::NewDefaultAllocator();
    Isolate::CreateParams params;
    params.array_buffer_allocator = ex->allocator;
    if (memory_limit_bytes) params.constraints.ConfigureDefaultsFromHeapSize(0, memory_limit_bytes);
    ex->isolate = Isolate::New(params);
    if (!ex->isolate) { delete ex->allocator; delete ex; return nullptr; }
    ex->heap_limit = memory_limit_bytes;
    ex->max_stack = max_stack_bytes;
    ex->isolate->SetData(0, ex);
    ex->isolate->SetMicrotasksPolicy(MicrotasksPolicy::kExplicit);
    if (memory_limit_bytes) ex->isolate->AddNearHeapLimitCallback(NearHeapLimit, ex);
    {
        Locker locker(ex->isolate);
        Isolate::Scope scope(ex->isolate);
        HandleScope handles(ex->isolate);
        UpdateStackLimit(ex);
        Local<Context> context = Context::New(ex->isolate);
        ex->context.Reset(ex->isolate, context);
    }
    return ex;
}

PDFTEXT_API void pdftext_destroy(pdftext_extractor *ex)
{
    if (!ex) return;
    if (ex->isolate) {
        {
            Locker locker(ex->isolate);
            Isolate::Scope scope(ex->isolate);
            ex->extract_fn.Reset();
            ex->main_module.Reset();
            ex->worker_module.Reset();
            ex->context.Reset();
        }
        ex->isolate->Dispose();
    }
    delete ex->allocator;
    delete ex;
}

PDFTEXT_API int pdftext_init(pdftext_extractor *ex, const char *pdf_mjs_path, const char *pdf_worker_mjs_path)
{
    if (!ex) return PDFTEXT_ERROR;
    ex->error.clear();
    if (ex->broken) { SetError(ex, "init: the extractor is broken; recreate it"); return PDFTEXT_BROKEN; }
    if (!ex->extract_fn.IsEmpty()) { SetError(ex, "init: already initialised"); return PDFTEXT_ERROR; }
    if (!pdf_mjs_path || !pdf_worker_mjs_path) { SetError(ex, "init: null path"); return PDFTEXT_ERROR; }
    ex->main_path = pdf_mjs_path;
    ex->worker_path = pdf_worker_mjs_path;

    CallScope call(ex);
    Isolate *isolate = ex->isolate;
    Local<Context> context = call.context;
    TryCatch tc(isolate);
    (void)context->Global()->Set(context, String::NewFromUtf8Literal(isolate, "__pdftext_cancelled"),
        Function::New(context, JsCancelled).ToLocalChecked());

    Local<String> poly = String::NewFromUtf8(isolate, pdftext_polyfills_js, NewStringType::kNormal,
        static_cast<int>(pdftext_polyfills_js_len)).ToLocalChecked();
    ScriptOrigin poly_origin(String::NewFromUtf8Literal(isolate, "<pdftext-polyfills>"));
    Local<Script> script;
    if (!Script::Compile(context, poly, &poly_origin).ToLocal(&script) || script->Run(context).IsEmpty()) {
        SetErrorFromTryCatch(ex, tc, "init (polyfills)");
        return FailCode(ex);
    }

    Local<Module> module;
    if (!CompileModule(ex, "<pdftext-extract>", std::string(pdftext_extract_mjs, pdftext_extract_mjs_len)).ToLocal(&module)
        || !module->InstantiateModule(context, ResolveModule).FromMaybe(false)) {
        SetErrorFromTryCatch(ex, tc, "init (pdf.js modules)");
        return FailCode(ex);
    }
    Local<Value> evaluated;
    if (!module->Evaluate(context).ToLocal(&evaluated) || !evaluated->IsPromise()) {
        SetErrorFromTryCatch(ex, tc, "init (pdf.js modules)");
        return FailCode(ex);
    }
    Local<Promise> promise = evaluated.As<Promise>();
    int rc = Drive(ex, promise, "init (pdf.js modules)");
    if (rc == 0 && promise->State() == Promise::kRejected) {
        SetErrorFromValue(ex, promise->Result(), "init (pdf.js modules)");
        rc = FailCode(ex);
    }
    if (rc == 0) {
        Local<Value> fn;
        if (context->Global()->Get(context, String::NewFromUtf8Literal(isolate, "__pdftext_extract")).ToLocal(&fn) && fn->IsFunction())
            ex->extract_fn.Reset(isolate, fn.As<Function>());
        else { SetError(ex, "init: the extraction module did not define __pdftext_extract"); rc = PDFTEXT_ERROR; }
    }
    return rc;
}

PDFTEXT_API int pdftext_extract(pdftext_extractor *ex, const uint8_t *pdf, size_t len, int max_pages,
                                char **out_json, size_t *out_len)
{
    if (out_json) *out_json = nullptr;
    if (out_len) *out_len = 0;
    if (!ex || !out_json) return PDFTEXT_ERROR;
    ex->error.clear();
    if (ex->broken) { SetError(ex, "extract: the extractor is broken; recreate it"); return PDFTEXT_BROKEN; }
    if (ex->cancel) { ex->broken = true; SetError(ex, "extract: cancelled"); return PDFTEXT_CANCELLED; }
    if (ex->extract_fn.IsEmpty()) { SetError(ex, "extract: call pdftext_init first"); return PDFTEXT_ERROR; }
    if (!pdf && len) { SetError(ex, "extract: null data"); return PDFTEXT_ERROR; }

    CallScope call(ex);
    Isolate *isolate = ex->isolate;
    Local<Context> context = call.context;
    Drain(ex);
    TryCatch tc(isolate);

    std::unique_ptr<BackingStore> store = ArrayBuffer::NewBackingStore(isolate, len);
    if (len) memcpy(store->Data(), pdf, len);
    Local<Value> args[2] = { ArrayBuffer::New(isolate, std::move(store)), Integer::New(isolate, max_pages) };
    Local<Value> result;
    if (!ex->extract_fn.Get(isolate)->Call(context, Undefined(isolate), 2, args).ToLocal(&result) || !result->IsPromise()) {
        SetErrorFromTryCatch(ex, tc, "extract");
        return FailCode(ex);
    }
    Local<Promise> promise = result.As<Promise>();
    int rc = Drive(ex, promise, "extract");
    if (rc == 0) {
        Local<Value> v = promise->Result();
        if (promise->State() == Promise::kRejected) {
            SetErrorFromValue(ex, v, "extract");
            rc = FailCode(ex);
        } else if (!v->IsString()) {
            SetError(ex, "extract: the result is not a string");
            rc = PDFTEXT_ERROR;
        } else {
            Local<String> s = v.As<String>();
            size_t n = s->Utf8LengthV2(isolate);
            char *out = static_cast<char *>(malloc(n + 1));
            if (!out) { SetError(ex, "extract: out of memory for the result"); rc = PDFTEXT_ERROR; }
            else {
                s->WriteUtf8V2(isolate, out, n + 1, String::WriteFlags::kNullTerminate);
                out[n] = 0;
                *out_json = out;
                if (out_len) *out_len = n;
                Local<Value> pe;
                if (context->Global()->Get(context, String::NewFromUtf8Literal(isolate, "__pdftext_pageError")).ToLocal(&pe) && pe->IsString()) {
                    std::string e = ToUtf8(isolate, pe);
                    if (!e.empty()) { SetError(ex, e); rc = PDFTEXT_OK_PAGE_ERRORS; }
                }
            }
        }
    }
    if (!ex->broken) Drain(ex);
    return rc;
}

PDFTEXT_API void pdftext_free(char *p) { free(p); }

PDFTEXT_API const char *pdftext_last_error(pdftext_extractor *ex) { return ex ? ex->error.c_str() : ""; }

PDFTEXT_API void pdftext_cancel(pdftext_extractor *ex)
{
    if (!ex) return;
    ex->cancel = true;
    if (ex->isolate) ex->isolate->TerminateExecution();   // thread-safe; a no-op cost when idle (the next call sees the flag)
}

PDFTEXT_API const char *pdftext_version(void)
{
    static std::string v = std::string(PDFTEXT_VERSION) + " v8 " + V8::GetVersion();
    return v.c_str();
}

} // extern "C"
