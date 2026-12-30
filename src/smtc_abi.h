#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <inspectable.h>
#include <asyncinfo.h>
#include <winstring.h>
#include <cstdint>

// Raw WinRT COM ABI definitions for Windows.Media.Control (SMTC).
// Exact IIDs and vtable layouts verified against Windows.Media.winmd.

namespace smtc_abi {

struct TimeSpan {
    int64_t Duration; // 100-nanosecond units
};

struct DateTime {
    int64_t UniversalTime; // 100-ns since Jan 1, 1601 UTC
};

enum class PlaybackStatus : int32_t {
    Closed = 0,
    Opened = 1,
    Changing = 2,
    Stopped = 3,
    Playing = 4,
    Paused = 5
};

// Generic IAsyncOperation<T> vtable (IInspectable + put_Completed / get_Completed / GetResults)
template <typename TResult>
struct IAsyncOperationRaw : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(TResult* results) = 0;
};

// Generic IVectorView<T> vtable (IInspectable + GetAt / get_Size / IndexOf / GetMany)
template <typename TItem>
struct IVectorViewRaw : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(uint32_t index, TItem* item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(uint32_t* size) = 0;
    virtual HRESULT STDMETHODCALLTYPE IndexOf(TItem value, uint32_t* index, boolean* found) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(uint32_t startIndex, uint32_t capacity, TItem* items, uint32_t* actual) = 0;
};

struct IPlaybackControls;
struct IPlaybackInfo;
struct ITimelineProperties;
struct IMediaProperties;
struct ISession;
struct ISessionManager;
struct ISessionManagerStatics;

// {00000036-0000-0000-c000-000000000046}
static constexpr GUID IID_IAsyncInfoRaw =
    {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

// {6501a3e6-bc7a-503a-bb1b-68f158f3fb03}
static constexpr GUID IID_IPlaybackControls =
    {0x6501a3e6, 0xbc7a, 0x503a, {0xbb, 0x1b, 0x68, 0xf1, 0x58, 0xf3, 0xfb, 0x03}};

struct IPlaybackControls : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsPlayEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPauseEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsStopEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsRecordEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsFastForwardEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsRewindEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsNextEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPreviousEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsChannelUpEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsChannelDownEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPlayPauseToggleEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsShuffleEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsRepeatEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPlaybackRateEnabled(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPlaybackPositionEnabled(boolean* value) = 0;
};

// {94b4b6cf-e8ba-51ad-87a7-c10ade106127}
static constexpr GUID IID_IPlaybackInfo =
    {0x94b4b6cf, 0xe8ba, 0x51ad, {0x87, 0xa7, 0xc1, 0x0a, 0xde, 0x10, 0x61, 0x27}};

struct IPlaybackInfo : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Controls(IPlaybackControls** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PlaybackStatus(PlaybackStatus* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PlaybackType(IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AutoRepeatMode(IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PlaybackRate(IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsShuffleActive(IInspectable** value) = 0;
};

// {ede34136-6f25-588d-8ecf-ea5b6735aaa5}
static constexpr GUID IID_ITimelineProperties =
    {0xede34136, 0x6f25, 0x588d, {0x8e, 0xcf, 0xea, 0x5b, 0x67, 0x35, 0xaa, 0xa5}};

struct ITimelineProperties : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_StartTime(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_EndTime(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_MinSeekTime(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_MaxSeekTime(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Position(TimeSpan* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_LastUpdatedTime(DateTime* value) = 0;
};

// {68856cf6-adb4-54b2-ac16-05837907acb6}
static constexpr GUID IID_IMediaProperties =
    {0x68856cf6, 0xadb4, 0x54b2, {0xac, 0x16, 0x05, 0x83, 0x79, 0x07, 0xac, 0xb6}};

struct IMediaProperties : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Title(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Subtitle(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AlbumArtist(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Artist(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AlbumTitle(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TrackNumber(int32_t* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Genres(IVectorViewRaw<HSTRING>** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AlbumTrackCount(int32_t* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PlaybackType(IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Thumbnail(IInspectable** value) = 0;
};

// {7148c835-9b14-5ae2-ab85-dc9b1c14e1a8}
static constexpr GUID IID_ISession =
    {0x7148c835, 0x9b14, 0x5ae2, {0xab, 0x85, 0xdc, 0x9b, 0x1c, 0x14, 0xe1, 0xa8}};

struct ISession : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_SourceAppUserModelId(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetMediaPropertiesAsync(IAsyncOperationRaw<IMediaProperties*>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTimelineProperties(ITimelineProperties** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlaybackInfo(IPlaybackInfo** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryPlayAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryPauseAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryStopAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryRecordAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryFastForwardAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryRewindAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySkipNextAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySkipPreviousAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeChannelUpAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeChannelDownAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryTogglePlayPauseAsync(IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeAutoRepeatModeAsync(int32_t mode, IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangePlaybackRateAsync(double rate, IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeShuffleActiveAsync(boolean state, IAsyncOperationRaw<boolean>** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangePlaybackPositionAsync(int64_t position, IAsyncOperationRaw<boolean>** operation) = 0;
};

// {cace8eac-e86e-504a-ab31-5ff8ff1bce49}
static constexpr GUID IID_ISessionManager =
    {0xcace8eac, 0xe86e, 0x504a, {0xab, 0x31, 0x5f, 0xf8, 0xff, 0x1b, 0xce, 0x49}};

struct ISessionManager : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSession(ISession** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSessions(IVectorViewRaw<ISession*>** result) = 0;
};

// {2050c4ee-11a0-57de-aed7-c97c70338245}
static constexpr GUID IID_ISessionManagerStatics =
    {0x2050c4ee, 0x11a0, 0x57de, {0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45}};

struct ISessionManagerStatics : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RequestAsync(IAsyncOperationRaw<ISessionManager*>** operation) = 0;
};

} // namespace smtc_abi
