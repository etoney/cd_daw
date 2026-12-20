// Windows only: decodes an audio file through Media Foundation (Windows' own decoders), for files JUCE's readers
// don't take there, such as Apple's AAC (.m4a) song previews. Kept apart from JUCE so the Windows headers stay here.
#if defined(_WIN32)
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

bool cddMediaFoundationDecode (const wchar_t* path, std::vector<float>& out, int& channels, int& sampleRate)
{
    out.clear(); channels = 0; sampleRate = 0;
    const HRESULT co = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
    const bool coInit = SUCCEEDED (co);   // RPC_E_CHANGED_MODE: COM is already on for this thread, which is fine
    if (FAILED (MFStartup (MF_VERSION, MFSTARTUP_NOSOCKET)))
    {
        if (coInit) CoUninitialize();
        return false;
    }
    bool ok = false;
    IMFSourceReader* reader = nullptr;
    if (SUCCEEDED (MFCreateSourceReaderFromURL (path, nullptr, &reader)) && reader != nullptr)
    {
        reader->SetStreamSelection ((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
        IMFMediaType* want = nullptr;
        HRESULT hr = MFCreateMediaType (&want);
        if (SUCCEEDED (hr))
        {
            want->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            want->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_Float);
            hr = reader->SetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want);
            want->Release();
        }
        IMFMediaType* got = nullptr;
        if (SUCCEEDED (hr) && SUCCEEDED (reader->GetCurrentMediaType ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got)) && got != nullptr)
        {
            UINT32 ch = 0, sr = 0, bits = 0;
            got->GetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, &ch);
            got->GetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr);
            got->GetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
            got->Release();
            if (ch > 0 && sr > 0 && (bits == 0 || bits == 32))
            {
                const size_t cap = (size_t) sr * ch * 600;   // ten minutes at most
                for (;;)
                {
                    DWORD flags = 0;
                    IMFSample* sample = nullptr;
                    if (FAILED (reader->ReadSample ((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample))) break;
                    if (sample != nullptr)
                    {
                        IMFMediaBuffer* buf = nullptr;
                        if (SUCCEEDED (sample->ConvertToContiguousBuffer (&buf)) && buf != nullptr)
                        {
                            BYTE* p = nullptr; DWORD len = 0;
                            if (SUCCEEDED (buf->Lock (&p, nullptr, &len)) && p != nullptr)
                            {
                                const float* f = reinterpret_cast<const float*> (p);
                                out.insert (out.end(), f, f + len / sizeof (float));
                                buf->Unlock();
                            }
                            buf->Release();
                        }
                        sample->Release();
                    }
                    if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0 || (flags & MF_SOURCE_READERF_ERROR) != 0 || out.size() > cap) break;
                }
                channels = (int) ch; sampleRate = (int) sr;
                ok = out.size() >= (size_t) ch * 1000;
            }
        }
        reader->Release();
    }
    MFShutdown();
    if (coInit) CoUninitialize();
    return ok;
}
#endif
