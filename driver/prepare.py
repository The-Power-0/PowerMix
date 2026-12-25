"""Transform only Microsoft's pinned MS-PL-licensed SysVAD sample.
Run on a clean checkout. Fail closed if source landmarks change.
"""
import pathlib, re, shutil, sys
BASE = pathlib.Path(sys.argv[1]).resolve() / 'audio/sysvad'
HERE = pathlib.Path(__file__).resolve().parent
def edit(rel, transform):
    p=BASE/rel
    original=p.read_text(encoding='utf-8-sig')
    updated=transform(original)
    if original==updated: raise ValueError('no change: '+rel)
    p.write_text(updated,encoding='utf-8')
def once(s,a,b):
    if s.count(a)!=1: raise ValueError(f'expected one landmark: {a[:100]!r}, got {s.count(a)}')
    return s.replace(a,b)
def re_once(s,a,b):
    s,n=re.subn(a,b,s,flags=re.S)
    if n!=1: raise ValueError(f'expected one regex: {a}, got {n}')
    return s
def fixed_table(s,name,channels):
    # Replace each table with a single format. Update all mode pointers.
    mask='KSAUDIO_SPEAKER_MONO' if channels==1 else 'KSAUDIO_SPEAKER_STEREO'
    align=2*channels
    body=f'''{name}[] =
{{
    {{
        {{sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE),0,0,0,
          STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM),
          STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)}},
        {{{{WAVE_FORMAT_EXTENSIBLE,{channels},48000,{48000*align},{align},16,
            sizeof(WAVEFORMATEXTENSIBLE)-sizeof(WAVEFORMATEX)}},
          16,{mask},STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM)}}
    }}
}};'''
    s=re_once(s,rf'{name}\[\]\s*=\s*\{{.*?\n\}};',lambda _:body)
    s=re.sub(rf'{name}\[(?:\d+|SIZEOF_ARRAY\({name}\)\s*-\s*1)\]',name+'[0]',s)
    return s
def speaker(s,prefix):
    for kind in ['AudioEngine','HostPin','OffloadPin']:
        s=fixed_table(s,prefix+kind+'SupportedDeviceFormats',2)
    s=re.sub(r'(#define\s+\w+_(?:HOST|OFFLOAD)_\w+_SAMPLE_RATE\s+)\d+',r'\g<1>48000',s)
    s=re.sub(r'(#define\s+\w+_MAX_INPUT_SYSTEM_STREAMS\s+)\d+',r'\g<1>1',s)
    s=re.sub(r'(#define\s+\w+_MAX_OUTPUT_LOOPBACK_STREAMS\s+)MAX_OUTPUT_LOOPBACK_STREAMS',r'\g<1>1',s)
    return s
edit('EndpointsCommon/speakerwavtable.h',lambda s:speaker(s,'Speaker'))
edit('EndpointsCommon/speakerhpwavtable.h',lambda s:speaker(s,'SpeakerHp'))
def mic(s):
    s=fixed_table(s,'MicInPinSupportedDeviceFormats',1)
    s=re.sub(r'(#define\s+MICIN_(?:MIN|MAX)_SAMPLE_RATE\s+)\d+',r'\g<1>48000',s)
    return re.sub(r'(#define\s+MICIN_MAX_INPUT_STREAMS\s+)\d+',r'\g<1>1',s)
edit('TabletAudioSample/micinwavtable.h',mic)
edit('TabletAudioSample/micintoptable.h',lambda s:once(s,'0xd48deb08, 0xfd1c, 0x4d1e, 0xb8, 0x21, 0x90, 0x64, 0xd4, 0x9a, 0xe9, 0x6e','0x6b8e7631, 0x5d09, 0x4f1e, 0xbc, 0x61, 0xef, 0x05, 0x1b, 0x39, 0x4d, 0x2a'))
def pairs(s):
    s=once(s,'    &HdmiMiniports,\n    &SpdifMiniports,\n','')
    s=once(s,'    &MicArray1Miniports,\n    &MicArray2Miniports,\n    &MicArray3Miniports,\n','')
    return s
edit('TabletAudioSample/minipairs.h',pairs)
def adapter(s):
    s=once(s,'extern "C" DRIVER_INITIALIZE DriverEntry;','extern "C" void PowerMixInitializeRoutes();\nextern "C" DRIVER_INITIALIZE DriverEntry;')
    s=once(s,'    DPF(D_TERSE, ("[DriverEntry]"));','    PowerMixInitializeRoutes();\n    DPF(D_TERSE, ("[DriverEntry]"));')
    s=once(s,'    DPF(D_VERBOSE, ("DoNotCreateDataFiles: %u", g_DoNotCreateDataFiles));','    g_DoNotCreateDataFiles = 1; // PowerMix never records\n    g_DisableBthScoBypass = 1; // Do not claim real Bluetooth hardware\n    g_DisableUsbSideband = 1; // Do not claim real USB hardware\n    DPF(D_VERBOSE, ("DoNotCreateDataFiles: %u", g_DoNotCreateDataFiles));')
    return s
edit('adapter.cpp',adapter)
def stream(s):
    s=once(s,'#define MINWAVERTSTREAM_POOLTAG', '#include "route_kernel.hpp"\n#define MINWAVERTSTREAM_POOLTAG')
    s=once(s,'    m_bCapture = Capture_;','''    m_bCapture = Capture_;
    // Reject non-PCM/offload, and enforce frame alignment at the driver boundary.
    if (m_pMiniport->m_DeviceType != eSpeakerDevice &&
        m_pMiniport->m_DeviceType != eSpeakerHpDevice &&
        m_pMiniport->m_DeviceType != eMicInDevice) return STATUS_NOT_SUPPORTED;
    const USHORT pmChannels = m_pMiniport->m_DeviceType == eMicInDevice ? 1 : 2;
    if (pWfEx->nSamplesPerSec != 48000 || pWfEx->nChannels != pmChannels ||
        pWfEx->wBitsPerSample != 16 || pWfEx->nBlockAlign != pmChannels*2 ||
        pWfEx->nAvgBytesPerSec != 48000u*pmChannels*2 ||
        pWfEx->wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
        pWfEx->cbSize < sizeof(WAVEFORMATEXTENSIBLE)-sizeof(WAVEFORMATEX) ||
        !IsEqualGUIDAligned(reinterpret_cast<PWAVEFORMATEXTENSIBLE>(pWfEx)->SubFormat,KSDATAFORMAT_SUBTYPE_PCM) ||
        m_pMiniport->IsOffloadPin(Pin_)) return STATUS_NOT_SUPPORTED;''')
    # No tone generation, no recording, no optional sample file writer.
    start=s.index('    if (m_bCapture)\n    {\n        ReadRegistrySettings();')
    end=s.index('    ntStatus = m_pMiniport->StreamCreated',start)
    # Keep intervening comments only if required; sample has none with code.
    s=s[:start]+s[end:]
    s=once(s,'''        if (!g_DoNotCreateDataFiles)
        {
            // Read from buffer and write to a file.
            ReadBytes(ByteDisplacement);
        }''','''        ReadBytes(ByteDisplacement);''')
    for method,body in [('WriteBytes','''    if (!m_pDmaBuffer || !m_ulDmaBufferSize) return;
    const bool mic = m_pMiniport->m_DeviceType == eMicInDevice;
    const ULONG align = mic ? 2 : 4;
    ULONG offset = static_cast<ULONG>(m_ullLinearPosition % m_ulDmaBufferSize);
    if (ByteDisplacement > m_ulDmaBufferSize) {
        offset = static_cast<ULONG>((m_ullLinearPosition + ByteDisplacement - m_ulDmaBufferSize) % m_ulDmaBufferSize);
        ByteDisplacement = m_ulDmaBufferSize;
    }
    if ((offset % align) || (ByteDisplacement % align) || (m_ulDmaBufferSize % align)) {
        RtlZeroMemory(m_pDmaBuffer,m_ulDmaBufferSize);return;
    }
    while (ByteDisplacement) {
        ULONG n = min(ByteDisplacement,m_ulDmaBufferSize-offset);
        if (mic) pmMic.pull(m_pDmaBuffer+offset,n,true);
        else if (m_pMiniport->m_DeviceType == eSpeakerDevice &&
                 !m_pMiniport->m_MixDrmRights.CopyProtect && !m_pMiniport->m_MixDrmRights.DigitalOutputDisable)
            pmGame.pull(m_pDmaBuffer+offset,n,false);
        else RtlZeroMemory(m_pDmaBuffer+offset,n);
        offset=(offset+n)%m_ulDmaBufferSize;ByteDisplacement-=n;
    }'''),('ReadBytes','''    if (!m_pDmaBuffer || !m_ulDmaBufferSize) return;
    const bool mic = m_pMiniport->m_DeviceType == eSpeakerHpDevice;
    PmRoute& route = mic ? pmMic : pmGame;
    if (m_pMiniport->m_MixDrmRights.CopyProtect || m_pMiniport->m_MixDrmRights.DigitalOutputDisable) {
        route.reset();return;
    }
    ULONGLONG linear=m_ullLinearPosition;
    ULONG offset = static_cast<ULONG>(linear % m_ulDmaBufferSize);
    // Limit work after a stall and retain only newest frames.
    ULONG cap = min(m_ulDmaBufferSize,3840u);
    if (ByteDisplacement > cap) {
        linear+=ByteDisplacement-cap;offset=static_cast<ULONG>(linear%m_ulDmaBufferSize);
        ByteDisplacement=cap;route.reset();
    }
    if ((offset%4)||(ByteDisplacement%4)||(m_ulDmaBufferSize%4)) {route.reset();return;}
    // Never replay an uncommitted or overwritten cyclic DMA packet. The
    // 0.3.0 driver requires event-driven packet notifications for routing.
    if (!m_ulNotificationsPerBuffer || m_ulDmaBufferSize%m_ulNotificationsPerBuffer) {
        route.reset();return;
    }
    const ULONG packetSize=m_ulDmaBufferSize/m_ulNotificationsPerBuffer;
    if (!packetSize || packetSize%4) {route.reset();return;}
    while (ByteDisplacement) {
        const ULONG packet=static_cast<ULONG>(linear/packetSize);
        ULONG n=min(ByteDisplacement,packetSize-offset%packetSize);
        const ULONG latest=m_ulLastOsWritePacket;
        if (latest!=ULONG_MAX && ULONG(latest-packet)<m_ulNotificationsPerBuffer)
            route.push(m_pDmaBuffer+offset,n);
        else route.silence(n);
        linear+=n;offset=(offset+n)%m_ulDmaBufferSize;ByteDisplacement-=n;
    }''')]:
        pat=rf'(VOID CMiniportWaveRTStream::{method}\b.*?\n\{{).*?\n\}}'
        s=re_once(s,pat,lambda m:m.group(1)+'\n'+body+'\n}')
    s=once(s,'    m_SaveData.Disable(drmRights->CopyProtect);','''    m_SaveData.Disable(drmRights->CopyProtect);
    // Drop buffered PCM whenever stream DRM rights change.
    if (m_pMiniport->m_DeviceType == eSpeakerHpDevice) pmMic.reset();
    else if (m_pMiniport->m_DeviceType == eSpeakerDevice) pmGame.reset();''')
    for state in ('STOP','PAUSE'):
        s=once(s,'        case KSSTATE_'+state+':','''        case KSSTATE_'''+state+''':
            if (m_pMiniport->m_DeviceType == eSpeakerHpDevice || m_pMiniport->m_DeviceType == eMicInDevice) pmMic.reset();
            else if (m_pMiniport->m_DeviceType == eSpeakerDevice) pmGame.reset();''')
    s=once(s,'    m_KsState = State_;','''    m_KsState = State_;
    if (State_ == KSSTATE_STOP || State_ == KSSTATE_PAUSE) {
        if (m_pMiniport->m_DeviceType == eSpeakerHpDevice || m_pMiniport->m_DeviceType == eMicInDevice) pmMic.reset();
        else if (m_pMiniport->m_DeviceType == eSpeakerDevice) pmGame.reset();
    }''')
    return s
edit('EndpointsCommon/minwavertstream.cpp',stream)
for f in ('route_fifo.hpp','route_kernel.hpp'):
    shutil.copyfile(HERE/f,BASE/'EndpointsCommon'/f)
# Keep compiled sideband helpers for sample compatibility; disable them at runtime. Build no APO.
edit('TabletAudioSample/TabletAudioSample.vcxproj',lambda s:once(s.replace('<TargetName>TabletAudioSample</TargetName>','<TargetName>PowerMixAudio</TargetName>'),'    <Inf Exclude="@(Inx)" Include="*.inx" />','    <!-- INF stamped and checked independently by build.ps1. -->'))
# Delete unused INF files in the isolated checkout, generate only our package.
for inx in (BASE/'TabletAudioSample').glob('*.inx'): inx.unlink()
shutil.copyfile(HERE/'PowerMixAudio.inx',BASE/'TabletAudioSample'/'PowerMixAudio.inx')
print('PowerMix driver source prepared.')
