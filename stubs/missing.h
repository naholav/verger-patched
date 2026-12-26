#include <winternl.h>
#include <psapi.h>

typedef LONG NTSTATUS_;
#define ST_OK 0
#define ST_PENDING 0x103
#define ST_NOTIMPL ((NTSTATUS_)0xC0000002)

typedef NTSTATUS_ (WINAPI *setiocompl_fn)(HANDLE, ULONG_PTR, ULONG_PTR, NTSTATUS_, ULONG_PTR);
static setiocompl_fn pNtSetIoCompletion;

/* Wait completion packets ("post this completion as soon as that object is signalled"), which Wine does not have.
   The waits run on threads of their own and not in the thread pool, because a cancel has to say for certain whether the signal
   had come before it: CoreMessaging asks for that, and a signal that was taken but reported as "cancelled" is a wake-up that
   nobody ever gets. The pool drops such a signal. Here the waiting thread itself answers the cancel. */
enum { CANCELLED, ARMED, FIRED, CANCELLING };
typedef struct {
    HANDLE iocp, target; void *key, *apc; NTSTATUS_ st; ULONG_PTR info;
    int state, refs;    /* refs: one for the table, one for the waiting thread, one for a cancel in progress */
    struct waiter *w;
} assoc;
#define NWAIT (MAXIMUM_WAIT_OBJECTS - 1)
typedef struct waiter { HANDLE changed; int n; assoc *a[NWAIT]; struct waiter *next; } waiter;
#define NPKT 4096
static struct { HANDLE h; assoc *a; } pkts[NPKT];
static waiter *waiters;
static SRWLOCK pktlock = SRWLOCK_INIT;              /* guards all of the above */
static CONDITION_VARIABLE pktdone = CONDITION_VARIABLE_INIT;
static BOOLEAN (WINAPI *shutting_down)(void);       /* the waiting threads are gone then */

static void assoc_drop(assoc *a) { if (a && !--a->refs) { CloseHandle(a->iocp); CloseHandle(a->target); free(a); } }

static assoc **slot_for(HANDLE h, BOOL create)
{
    for (int i = 0; i < NPKT; i++) if (pkts[i].h == h) return &pkts[i].a;
    if (!create) return NULL;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < NPKT; i++) if (!pkts[i].h) { pkts[i].h = h; pkts[i].a = NULL; return &pkts[i].a; }
        /* Closing a packet is not seen here, so the table can fill up: give the slots back that wait for nothing. */
        for (int i = 0; i < NPKT; i++)
            if (!pkts[i].a || pkts[i].a->state < ARMED || pkts[i].a->state == FIRED) { assoc_drop(pkts[i].a); pkts[i].h = NULL; pkts[i].a = NULL; }
    }
    return NULL;
}

static void wcp_post(assoc *a)
{
    a->state = FIRED;
    pNtSetIoCompletion(a->iocp, (ULONG_PTR)a->key, (ULONG_PTR)a->apc, a->st, a->info);
}

static DWORD WINAPI waiter_main(void *arg)
{
    waiter *w = arg;
    HANDLE h[NWAIT + 1];
    AcquireSRWLockExclusive(&pktlock);
    for (;;) {
        int n = w->n;
        h[0] = w->changed;
        for (int i = 0; i < n; i++) h[i + 1] = w->a[i]->target;
        ReleaseSRWLockExclusive(&pktlock);
        DWORD r = WaitForMultipleObjects(n + 1, h, FALSE, INFINITE);
        AcquireSRWLockExclusive(&pktlock);          /* a[0..n) is as before: only this thread takes entries out */
        if (r > WAIT_OBJECT_0 && r <= WAIT_OBJECT_0 + n) wcp_post(w->a[r - WAIT_OBJECT_0 - 1]);
        else if (r >= WAIT_ABANDONED_0 + 1 && r <= WAIT_ABANDONED_0 + n) wcp_post(w->a[r - WAIT_ABANDONED_0 - 1]);
        int keep = 0;
        for (int i = 0; i < w->n; i++) {
            assoc *a = w->a[i];
            if (a->state == CANCELLING) { if (WaitForSingleObject(a->target, 0) == WAIT_OBJECT_0) wcp_post(a); else a->state = CANCELLED; }
            else if (r == WAIT_FAILED && a->state == ARMED && WaitForSingleObject(a->target, 0) == WAIT_FAILED) a->state = CANCELLED;
            if (a->state == ARMED) w->a[keep++] = a; else assoc_drop(a);
        }
        w->n = keep;
        WakeAllConditionVariable(&pktdone);
    }
}

/* under pktlock: ends the wait; TRUE when it ended without the signal */
static BOOL wcp_cancel(assoc *a)
{
    if (!a || (a->state != ARMED && a->state != CANCELLING)) return FALSE;
    a->refs++;
    a->state = CANCELLING;
    SetEvent(a->w->changed);
    while (a->state == CANCELLING && !(shutting_down && shutting_down())) SleepConditionVariableSRW(&pktdone, &pktlock, 1000, 0);
    if (a->state == CANCELLING) a->state = CANCELLED;
    BOOL cancelled = a->state != FIRED;
    assoc_drop(a);
    return cancelled;
}

/* under pktlock: puts `a` (may be NULL) into the packet's slot; a wait the packet still had is cancelled first */
static BOOL pkt_set(HANDLE pkt, assoc *a)
{
    assoc **s;
    while ((s = slot_for(pkt, TRUE)) && *s && ((*s)->state == ARMED || (*s)->state == CANCELLING)) wcp_cancel(*s);
    if (!s) return FALSE;
    assoc_drop(*s);
    *s = a;
    return TRUE;
}

static NTSTATUS_ WINAPI my_NtCreateWaitCompletionPacket(HANDLE *out, ACCESS_MASK acc, void *attr)
{
    HANDLE h = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!h) return (NTSTATUS_)0xC0000017;
    AcquireSRWLockExclusive(&pktlock);
    pkt_set(h, NULL);   /* same handle value as an old packet: that one was closed, and Windows cancels its wait then */
    ReleaseSRWLockExclusive(&pktlock);
    *out = h;
    return ST_OK;
}

static NTSTATUS_ WINAPI my_NtAssociateWaitCompletionPacket(HANDLE pkt, HANDLE iocp, HANDLE target, void *key, void *apc,
                                                           NTSTATUS_ st, ULONG_PTR info, BOOLEAN *already)
{
    assoc *a = calloc(1, sizeof(*a));
    HANDLE me = GetCurrentProcess();
    if (!a) return (NTSTATUS_)0xC0000017;
    if (!DuplicateHandle(me, target, me, &a->target, 0, FALSE, DUPLICATE_SAME_ACCESS)) { free(a); return (NTSTATUS_)0xC0000008; }
    if (!DuplicateHandle(me, iocp, me, &a->iocp, 0, FALSE, DUPLICATE_SAME_ACCESS)) { CloseHandle(a->target); free(a); return (NTSTATUS_)0xC0000008; }
    a->key = key; a->apc = apc; a->st = st; a->info = info; a->state = CANCELLED; a->refs = 1;
    if (already) *already = FALSE;
    AcquireSRWLockExclusive(&pktlock);
    if (!pkt_set(pkt, a)) { assoc_drop(a); ReleaseSRWLockExclusive(&pktlock); return (NTSTATUS_)0xC0000017; }
    if (WaitForSingleObject(a->target, 0) == WAIT_OBJECT_0) {
        wcp_post(a);
        if (already) *already = TRUE;
    } else {
        waiter *w = waiters;
        while (w && w->n == NWAIT) w = w->next;
        if (!w && (w = calloc(1, sizeof(*w)))) {
            HANDLE t = (w->changed = CreateEventW(NULL, FALSE, FALSE, NULL)) ? CreateThread(NULL, 0, waiter_main, w, 0, NULL) : NULL;
            if (t) { CloseHandle(t); w->next = waiters; waiters = w; }
            else { if (w->changed) CloseHandle(w->changed); free(w); w = NULL; }
        }
        if (!w) { pkt_set(pkt, NULL); ReleaseSRWLockExclusive(&pktlock); return (NTSTATUS_)0xC0000017; }
        a->state = ARMED; a->w = w; a->refs++;
        w->a[w->n++] = a;
        SetEvent(w->changed);
    }
    ReleaseSRWLockExclusive(&pktlock);
    return ST_OK;
}

static NTSTATUS_ WINAPI my_NtCancelWaitCompletionPacket(HANDLE pkt, BOOLEAN remove_signaled)
{
    AcquireSRWLockExclusive(&pktlock);
    assoc **s = slot_for(pkt, FALSE), *a = s ? *s : NULL;
    NTSTATUS_ st = !a || a->state == CANCELLED ? (NTSTATUS_)0xC0000120 : wcp_cancel(a) ? ST_OK : ST_PENDING;
    ReleaseSRWLockExclusive(&pktlock);
    return st;
}

static NTSTATUS_ WINAPI my_NtQueryWnfStateData(void *name, void *type, void *scope, ULONG *stamp, void *buf, ULONG *size)
{
    if (stamp) *stamp = 0;
    if (size) *size = 0;
    return ST_OK;
}
static NTSTATUS_ WINAPI my_RtlSubscribeWnf(void **sub, ...) { static int dummy; if (sub) *sub = &dummy; return ST_OK; }
static NTSTATUS_ WINAPI my_RtlUnsubscribeWnf(void *sub) { return ST_OK; }
static void WINAPI my_void(void) {}
static DWORD WINAPI my_zero(void) { return 0; }
static HRESULT WINAPI my_enotimpl(void) { return E_NOTIMPL; }
static HRESULT WINAPI my_ic_get_float(void *ctx, int param, float *v) { if (v) *v = 0; return S_OK; }
static DWORD WINAPI my_notfound(void) { return ERROR_NOT_FOUND; }
static UINT32 WINAPI my_GetFeatureVariant(UINT32 id, int t, UINT32 *payload, BOOL *notif)
{
    if (payload) *payload = 0;
    if (notif) *notif = FALSE;
    return 0;
}
static BOOL WINAPI my_SetThreadpoolWaitEx(PTP_WAIT w, HANDLE h, FILETIME *t, void *r) { SetThreadpoolWait(w, h, t); return FALSE; }
static BOOL WINAPI my_false(void) { return FALSE; }
static DWORD WINAPI my_status_zero(void *a, void *b, UINT32 *st) { if (st) *st = 0; return 0; }

static LONG WINAPI my_PackageFamilyNameFromFullName(PCWSTR full, UINT32 *len, PWSTR out)
{
    WCHAR fam[256];
    const WCHAR *us = wcschr(full, L'_'), *last = wcsrchr(full, L'_');
    if (!us || !last || us - full + lstrlenW(last) >= 255) return ERROR_INVALID_PARAMETER;
    memcpy(fam, full, (us - full) * sizeof(WCHAR));
    lstrcpyW(fam + (us - full), last);
    return put(fam, len, out);
}
static LONG WINAPI my_PackageFamilyNameFromId(const PACKAGE_ID *id, UINT32 *len, PWSTR out)
{
    return id && id->name && !lstrcmpiW(id->name, L"AppleInc.AppleMusicWin") ? put(FAMILY, len, out) : ERROR_NOT_FOUND;
}
static LONG WINAPI my_OpenPackageInfoByFullName(PCWSTR full, UINT32 r, void **ref)
{
    if (lstrcmpiW(full, FULL)) return ERROR_NOT_FOUND;
    *ref = (void *)1;
    return 0;
}
static LONG WINAPI my_GetPackageInfo(void *ref, UINT32 flags, UINT32 *len, BYTE *buf, UINT32 *count) { return pkginfo(flags, len, buf, count); }
static LONG WINAPI my_FindPackagesByPackageFamily(PCWSTR fam, UINT32 flags, UINT32 *count, PWSTR *names, UINT32 *buflen, WCHAR *buf, UINT32 *props)
{
    UINT32 need = lstrlenW(FULL) + 1;
    if (lstrcmpiW(fam, FAMILY)) { *count = 0; *buflen = 0; return 0; }
    if (!names || !buf || *count < 1 || *buflen < need) { *count = 1; *buflen = need; return ERROR_INSUFFICIENT_BUFFER; }
    lstrcpyW(buf, FULL); names[0] = buf; if (props) props[0] = 0;
    *count = 1; *buflen = need;
    return 0;
}

static void dbg(const char *fmt, ...)
{
    char b[512]; va_list ap; va_start(ap, fmt); wvsprintfA(b, fmt, ap); va_end(ap); OutputDebugStringA(b);
}
static HRESULT WINAPI my_CoWaitForMultipleObjects(DWORD flags, DWORD timeout, ULONG n, const HANDLE *h, DWORD *index)
{
    static HRESULT (WINAPI *wait)(DWORD, DWORD, ULONG, HANDLE *, DWORD *);
    if (!wait) wait = (void *)GetProcAddress(LoadLibraryW(L"combase.dll"), "CoWaitForMultipleHandles");
    DWORD cw = (flags & 1 ? 8 : 0) | (flags & 2 ? 0x10 : 0);
    return wait(cw, timeout, n, (HANDLE *)h, index);
}
static BOOL WINAPI my_RoTransformError(HRESULT old, HRESULT new_, void *msg) { return FALSE; }
static void WINAPI my_RoClearError(void)
{
    static HRESULT (WINAPI *set)(DWORD, void *);
    if (!set) set = (void *)GetProcAddress(LoadLibraryW(L"combase.dll"), "SetErrorInfo");
    if (set) set(0, NULL);
}
static HRESULT WINAPI my_RoGetMatchingRestrictedErrorInfo(HRESULT hr, void **out) { if (out) *out = NULL; return E_FAIL; }
static HRESULT WINAPI my_RoReportFailedDelegate(void *punk, void *info) { return S_OK; }
static BOOL WINAPI my_IsErrorPropagationEnabled(void) { return FALSE; }
static FARPROC WINAPI my_GetProcAddress(HMODULE m, LPCSTR name);
static void (WINAPI *real_Sleep)(DWORD);
static void WINAPI my_Sleep(DWORD ms)
{
    HMODULE m;
    if (ms == 1000 && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                         __builtin_return_address(0), &m) && m == GetModuleHandleW(L"dnssd.dll")) ms = 250;
    real_Sleep(ms);
}
/* The sample rate converter of the sound library. A sound server with a fixed rate gets every song converted to that rate, and
   CoreAudioToolbox does it. The library has a scale of its own for the quality (0 to 127), takes 64 unless the program asks for
   more, and the player never asks. At 64 a 44.1 kHz song is 0.1 dB down at 17.0 kHz and 2.6 dB at 19 kHz, and mirror images of
   it stand above 24 kHz. So ask for the best, with the library's public property. This has to come after the player has set up
   the queue, because switching on the time pitch unit takes the value back; the player primes every queue before it starts it.
   A song that has the rate of the sound server meets no converter and stays as it is, sample by sample. */
static int WINAPI my_AudioQueuePrime(void *queue, UINT32 frames, UINT32 *prepared)
{
    enum { ALGORITHM = 0x73726361 /* srca */, QUALITY = 0x73726371 /* srcq */ };
    static const UINT32 mastering = 0x62617473 /* bats */, best = 127;
    HMODULE lib = GetModuleHandleW(L"CoreAudioToolbox.dll");
    int (WINAPI *prime)(void *, UINT32, UINT32 *) = (void *)GetProcAddress(lib, "AudioQueuePrime");
    int (WINAPI *set)(void *, UINT32, const void *, UINT32) = (void *)GetProcAddress(lib, "AudioQueueSetProperty");
    if (set) { set(queue, ALGORITHM, &mastering, sizeof(mastering)); set(queue, QUALITY, &best, sizeof(best)); }
    return prime(queue, frames, prepared);
}
static int (WINAPI *real_LCMapStringEx)(LPCWSTR, DWORD, LPCWSTR, int, LPWSTR, int, LPNLSVERSIONINFO, LPVOID, LPARAM);
/* Wine rejects LCMAP_LINGUISTIC_CASING with ERROR_INVALID_FLAGS. WinUI uses it when uppercasing AccessKeys and turns that
   failure into a c0000602 fail-fast. Preserve every other flag and fall back to Wine's ordinary locale case mapping. */
static int WINAPI my_LCMapStringEx(LPCWSTR locale, DWORD flags, LPCWSTR src, int src_len, LPWSTR dst, int dst_len,
                                   LPNLSVERSIONINFO version, LPVOID reserved, LPARAM sort_handle)
{
    if (!real_LCMapStringEx) { SetLastError(ERROR_PROC_NOT_FOUND); return 0; }
    return real_LCMapStringEx(locale, flags & ~LCMAP_LINGUISTIC_CASING, src, src_len, dst, dst_len,
                              version, reserved, sort_handle);
}

static struct { const char *name; void *fn; } fixes[] = {
    {"AudioQueuePrime", (void *)my_AudioQueuePrime},
    {"RoTransformError", (void *)my_RoTransformError},
    {"RoClearError", (void *)my_RoClearError},
    {"RoGetMatchingRestrictedErrorInfo", (void *)my_RoGetMatchingRestrictedErrorInfo},
    {"RoReportFailedDelegate", (void *)my_RoReportFailedDelegate},
    {"IsErrorPropagationEnabled", (void *)my_IsErrorPropagationEnabled},
    {"HSTRING_UserSize64", NULL}, {"HSTRING_UserMarshal64", NULL}, {"HSTRING_UserUnmarshal64", NULL}, {"HSTRING_UserFree64", NULL},
    {"CoWaitForMultipleObjects", (void *)my_CoWaitForMultipleObjects},
    {"GetProcAddress", (void *)my_GetProcAddress},
    {"Sleep", (void *)my_Sleep},
    {"LCMapStringEx", (void *)my_LCMapStringEx},
    {"NtAlpcCreatePort", NULL}, {"NtAlpcAcceptConnectPort", NULL}, {"NtAlpcSendWaitReceivePort", NULL},
    {"NtAlpcDisconnectPort", NULL}, {"NtAlpcConnectPort", NULL}, {"NtAlpcImpersonateClientOfPort", NULL},
    {"NtAlpcQueryInformation", NULL}, {"AlpcInitializeMessageAttribute", NULL}, {"AlpcGetMessageAttribute", NULL},
    {"CoreUICreate", NULL}, {"D2D1CreateFactory", NULL}, {"D3DKMTQueryAdapterInfo", NULL}, {"NtCreateCompositionInputSink", NULL}, {"TF_Notify", NULL}, {"NdrStubCall3", NULL}, {"NtCloseCompositionInputSink", NULL}, {"SetWindowCompositionAttribute", NULL}, {"GetDispatcherQueueForCurrentThread", NULL}, {"CreateDispatcherQueueController", NULL}, {"DWriteCreateFactory", NULL}, {"D3D11CreateDevice", NULL}, {"GetWindowBand", NULL}, {"DCompositionCreateDevice", NULL}, {"DCompositionCreateDevice2", NULL}, {"DCompositionCreateDevice3", NULL}, {"DCompositionCreateSurfaceHandle", NULL}, {"GetApplicationLanguages", NULL}, {"LanguageListAsMuiForm", NULL}, {"VisualDiagnosticsPort_Register", NULL}, {"VisualDiagnosticsPort_Unregister", NULL},
    {"NtCreateWaitCompletionPacket", my_NtCreateWaitCompletionPacket},
    {"NtAssociateWaitCompletionPacket", my_NtAssociateWaitCompletionPacket},
    {"NtCancelWaitCompletionPacket", my_NtCancelWaitCompletionPacket},
    {"NtQueryWnfStateData", my_NtQueryWnfStateData},
    {"RtlSubscribeWnfStateChangeNotification", my_RtlSubscribeWnf},
    {"RtlUnsubscribeWnfStateChangeNotification", my_RtlUnsubscribeWnf},
    {"RecordFeatureError", my_void},
    {"UnsubscribeFeatureStateChangeNotification", my_void},
    {"GetFeatureVariant", my_GetFeatureVariant},
    {"SetThreadpoolWaitEx", my_SetThreadpoolWaitEx},
    {"PowerUnregisterFromEffectivePowerModeNotifications", my_zero},
    {"IsWindowInDestroy", my_false},
    {"ClosePackageInfo", my_zero},
    {"OpenPackageInfoByFullName", my_OpenPackageInfoByFullName},
    {"GetPackageInfo", my_GetPackageInfo},
    {"FindPackagesByPackageFamily", my_FindPackagesByPackageFamily},
    {"PackageFamilyNameFromFullName", my_PackageFamilyNameFromFullName},
    {"PackageFamilyNameFromId", my_PackageFamilyNameFromId},
    {"VerifyPackageFamilyName", my_zero},
    {"VerifyPackageFullName", my_zero},
    {"GetSystemMetadataPathForPackage", my_notfound},
    {"GetEffectivePackageStatusForUserSid", my_status_zero},
    {"OfferVirtualMemory", my_zero},
    {"ReclaimVirtualMemory", my_zero},
    {"DeriveAppContainerSidFromAppContainerName", my_enotimpl},
    {"GetThemeAnimationProperty", my_enotimpl},
    {"GetThemeAnimationTransform", my_enotimpl},
    {"GetThemeTimingFunction", my_enotimpl},
    {"EnableMouseInPointer", NULL}, {"EnableMouseInPointerForThread", NULL}, {"EnableMouseInPointerForWindow", NULL}, {"IsMouseInPointerEnabled", NULL},
    {"GetPointerType", NULL}, {"GetPointerInfo", NULL}, {"GetPointerFrameInfo", NULL}, {"GetPointerInfoHistory", NULL}, {"GetPointerFrameInfoHistory", NULL},
    {"GetPointerTouchInfo", NULL}, {"GetPointerPenInfo", NULL}, {"GetPointerDeviceRects", NULL}, {"GetPointerInputTransform", NULL},
    {"GetPointerDeviceProperties", NULL}, {"GetPointerCursorId", NULL},
    {"SHGetKnownFolderPath", NULL},
    {"FindResourceW", NULL}, {"FindResourceExW", NULL}, {"LoadResource", NULL},
    {"RaiseFailFastException", NULL},
    {"CreateWindowExW", NULL}, {"SetCursor", NULL},
    {"OpenThemeData", NULL},
    {"AddPointerInteractionContext", my_zero}, {"RemovePointerInteractionContext", my_zero}, {"ProcessPointerFramesInteractionContext", NULL},
    {"ResetInteractionContext", my_zero}, {"StopInteractionContext", my_zero}, {"SetPivotInteractionContext", my_zero},
    {"SetMouseWheelParameterInteractionContext", my_zero}, {"SetInertiaParameterInteractionContext", my_zero},
    {"SetCrossSlideParametersInteractionContext", my_zero}, {"GetMouseWheelParameterInteractionContext", my_ic_get_float},
    {"GetInertiaParameterInteractionContext", my_ic_get_float}, {"GetCrossSlideParameterInteractionContext", my_ic_get_float},
    {"OutputPredictionInteractionContext", my_enotimpl},
    {"CreateInteractionContext", NULL}, {"DestroyInteractionContext", NULL}, {"RegisterOutputCallbackInteractionContext", NULL},
    {"SetInteractionConfigurationInteractionContext", NULL}, {"GetInteractionConfigurationInteractionContext", NULL},
    {"SetPropertyInteractionContext", NULL}, {"GetPropertyInteractionContext", NULL}, {"GetStateInteractionContext", NULL},
    {"BufferPointerPacketsInteractionContext", NULL}, {"ProcessBufferedPacketsInteractionContext", NULL},
    {"CoCreateInstance", NULL}, {"RoGetAgileReference", NULL},
};

static struct { const char *dll; WORD ord; const char *name; void *fn; } ordfixes[] = {
    {"profapi.dll", 114, "GetAppContainerRegistryHandleFromName", NULL},
    {"ext-ms-win-ntuser-private-l1-1-1.dll", 2574, "IsShellManagedWindow", NULL},
    {"dcomp.dll", 1038, "DCompositionCreateTargetForHandle", NULL},
    {"dcomp.dll", 1040, "DCompositionCreateSharedVisualHandle", NULL},
    {"api-ms-win-rtcore-ntuser-private-l1-1-1.dll", 2503, "DelegateInput", NULL},
    {"api-ms-win-rtcore-ntuser-private-l1-1-1.dll", 2505, "amshim_delegated_input_verdict", NULL},
    {"USER32.dll", 2557, "amshim_dpi_convert_point", NULL},
};

static void patch_slot(ULONG_PTR *slot, void *fn)
{
    DWORD old;
    if (*slot == (ULONG_PTR)fn || !VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return;
    *slot = (ULONG_PTR)fn;
    VirtualProtect(slot, 8, old, &old);
}

static void patch_table(BYTE *base, const char *dll, IMAGE_THUNK_DATA *names, IMAGE_THUNK_DATA *iat)
{
    for (; names->u1.AddressOfData; names++, iat++) {
        if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {
            for (size_t i = 0; i < sizeof(ordfixes) / sizeof(*ordfixes); i++)
                if (ordfixes[i].fn && IMAGE_ORDINAL(names->u1.Ordinal) == ordfixes[i].ord && !lstrcmpiA(dll, ordfixes[i].dll))
                    patch_slot(&iat->u1.Function, ordfixes[i].fn);
            continue;
        }
        const char *n = (const char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name;
        for (size_t i = 0; i < sizeof(fixes) / sizeof(*fixes); i++)
            if (fixes[i].fn && !strcmp(n, fixes[i].name)) patch_slot(&iat->u1.Function, fixes[i].fn);
    }
}
static BOOL patch_module(BYTE *base)
{
    BOOL bound = TRUE;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir->VirtualAddress)
        for (IMAGE_IMPORT_DESCRIPTOR *d = (void *)(base + dir->VirtualAddress); d->Name; d++)
            if (d->OriginalFirstThunk) {
                IMAGE_THUNK_DATA *names = (void *)(base + d->OriginalFirstThunk), *iat = (void *)(base + d->FirstThunk);
                size_t n = 0;
                while (names[n].u1.AddressOfData) n++;
                bound = !n || iat[n - 1].u1.Function != names[n - 1].u1.AddressOfData;
                patch_table(base, (const char *)base + d->Name, names, iat);
            }
    dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (dir->VirtualAddress)
        for (IMAGE_DELAYLOAD_DESCRIPTOR *d = (void *)(base + dir->VirtualAddress); d->DllNameRVA; d++)
            if (d->Attributes.RvaBased && d->ImportNameTableRVA)
                patch_table(base, (const char *)base + d->DllNameRVA, (void *)(base + d->ImportNameTableRVA), (void *)(base + d->ImportAddressTableRVA));
    return bound;
}

static BYTE *patched[1024];
static size_t npatched;
static BOOL is_patched(BYTE *base)
{
    for (size_t i = 0; i < npatched; i++) if (patched[i] == base) return TRUE;
    return FALSE;
}
static void patch_all(void)
{
    HMODULE mods[1024];
    DWORD n;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &n)) return;
    for (DWORD i = 0; i < n / sizeof(HMODULE); i++)
        if (!is_patched((BYTE *)mods[i]) && patch_module((BYTE *)mods[i]) && npatched < 1024) patched[npatched++] = (BYTE *)mods[i];
}

static void CALLBACK on_dll(ULONG reason, const void *data, void *ctx)
{
    if (reason == 2) {
        BYTE *base = ((BYTE *const *)data)[3];
        for (size_t i = 0; i < npatched; i++) if (patched[i] == base) { patched[i] = patched[--npatched]; break; }
        return;
    }
    patch_all();
}

static const struct { const char *dll, *name; } procfixes[] = {
    {"coremessaging.dll", "GetDispatcherQueueForCurrentThread"},
    {"coremessaging.dll", "CreateDispatcherQueueController"},
    {"win32u.dll", "NtCreateCompositionInputSink"},
    {"win32u.dll", "NtCloseCompositionInputSink"},
    {"user32.dll", "EnableMouseInPointerForThread"},
    {"user32.dll", "GetPointerInfo"},
    {"user32.dll", "GetPointerType"},
    {"user32.dll", "GetPointerFrameInfo"},
    {"kernelbase.dll", "RaiseFailFastException"},
    {"kernel32.dll", "RaiseFailFastException"},
    {"msctf.dll", "TF_Notify"},
};
static FARPROC (WINAPI *real_GetProcAddress)(HMODULE, LPCSTR);

/* user32 ordinal 2582, NtUserScheduleDispatchNotification. CoreMessaging calls it when a thread gets work below input
   priority, and marks the thread "notification on its way"; while the mark is set it asks for nothing more. Windows then
   posts message 0x60 with wparam 0 to the thread's adapter window, and its handler clears the mark. Wine only answers 2
   ("scheduled"), so the one thing left is the 10 ms fallback timer that CoreMessaging sets itself. A WM_TIMER that comes
   while the dispatcher is suspended is dropped for good: the mark stays set, and the thread never takes that work again.
   On the thread that routes pointer input this left the window without a mouse. So post the message, as Windows does. */
#define WM_DISPATCH_NOTIFICATION 0x60
static int (WINAPI *real_ScheduleDispatchNotification)(HWND);
static void CALLBACK dispatch_due(PTP_CALLBACK_INSTANCE i, void *hwnd, PTP_TIMER t)
{
    char cls[32];
    CloseThreadpoolTimer(t);
    if (GetClassNameA(hwnd, cls, sizeof(cls)) && !strcmp(cls, "DcppUserAdapterWindowClass"))
        PostMessageW(hwnd, WM_DISPATCH_NOTIFICATION, 0, 0);
}
static int WINAPI my_ScheduleDispatchNotification(HWND hwnd)
{
    int r = real_ScheduleDispatchNotification(hwnd);
    PTP_TIMER t = r == 2 ? CreateThreadpoolTimer(dispatch_due, hwnd, NULL) : NULL;
    if (t) {
        LARGE_INTEGER due = {.QuadPart = -10 * 10000};     /* 10 ms, as the timer: waiting input goes first */
        FILETIME ft = {due.LowPart, due.HighPart};
        SetThreadpoolTimer(t, &ft, 0, 0);
    }
    return r;
}

static FARPROC WINAPI my_GetProcAddress(HMODULE m, LPCSTR name)
{
    char path[MAX_PATH];
    if (name == MAKEINTRESOURCEA(2582) && m == GetModuleHandleW(L"user32.dll")) {
        FARPROC p = real_GetProcAddress(m, name);
        if (p) { real_ScheduleDispatchNotification = (void *)p; return (FARPROC)my_ScheduleDispatchNotification; }
    }
    if (!IS_INTRESOURCE(name) && GetModuleFileNameA(m, path, MAX_PATH)) {
        const char *base = strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path;
        for (size_t i = 0; i < sizeof(procfixes) / sizeof(*procfixes); i++) {
            if (lstrcmpiA(base, procfixes[i].dll) || strcmp(name, procfixes[i].name)) continue;
            for (size_t j = 0; j < sizeof(fixes) / sizeof(*fixes); j++)
                if (fixes[j].fn && !strcmp(fixes[j].name, name)) return (FARPROC)fixes[j].fn;
        }
    }
    return real_GetProcAddress(m, name);
}

static void missing_init(void)
{
    real_GetProcAddress = (void *)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetProcAddress");
    real_LCMapStringEx = (void *)real_GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "LCMapStringEx");
    real_Sleep = (void *)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "Sleep");
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    NTSTATUS_ (WINAPI *reg)(ULONG, void *, void *, void **) = (void *)GetProcAddress(nt, "LdrRegisterDllNotification");
    void *cookie;
    pNtSetIoCompletion = (setiocompl_fn)GetProcAddress(nt, "NtSetIoCompletion");
    shutting_down = (void *)GetProcAddress(nt, "RtlDllShutdownInProgress");
    HMODULE cb = LoadLibraryW(L"combase.dll");
    for (size_t i = 0; i < sizeof(fixes) / sizeof(*fixes); i++)
        if (!fixes[i].fn && !strncmp(fixes[i].name, "HSTRING_User", 12)) {
            char n[64]; lstrcpynA(n, fixes[i].name, lstrlenA(fixes[i].name) - 1);
            fixes[i].fn = (void *)GetProcAddress(cb, n);
        }
    HMODULE alpc = LoadLibraryW(L"amshim.dll");
    if (!alpc) OutputDebugStringA("pkgshim: amshim.dll missing, WinUI will fail fast\n");
    for (size_t i = 0; alpc && i < sizeof(fixes) / sizeof(*fixes); i++)
        if (!fixes[i].fn) fixes[i].fn = (void *)GetProcAddress(alpc, fixes[i].name);
    for (size_t i = 0; alpc && i < sizeof(ordfixes) / sizeof(*ordfixes); i++)
        ordfixes[i].fn = (void *)GetProcAddress(alpc, ordfixes[i].name);
    void (WINAPI *init_d2d)(void) = alpc ? (void *)GetProcAddress(alpc, "amshim_init_d2d") : NULL;
    if (init_d2d) init_d2d();
    if (reg) reg(0, on_dll, NULL, &cookie);
    patch_all();
}
