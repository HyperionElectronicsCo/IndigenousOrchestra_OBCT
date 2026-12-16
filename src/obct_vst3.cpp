// Indigenous Orchestra's - OBCT - VST3 wrapper (instrument, stereo out, MIDI/note events in).
//
// This file is deliberately thin: every bit of audio and parameter logic lives in the
// host-tested core (obct_synth.h / obct_params.h). Here we only translate VST3 events,
// parameter queues and state streams to and from that core.
//
// Written against the Steinberg VST3 SDK 3.7.x / 3.8.x public API (helper classes AudioEffect and
// EditController). There is no custom GUI: hosts present the parameters through their generic UI.
#include "obct_branding.h"
#include "obct_synth.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

// NOTE: if you fork and publish this plug-in, generate your own class IDs.
const FUID kProcessorUID(0x4F424354, 0x494F5F31, 0x50726F63, 0x00000001);   // "OBCT" "IO_1" "Proc"
const FUID kControllerUID(0x4F424354, 0x494F5F31, 0x436F6E74, 0x00000001);  // "OBCT" "IO_1" "Cont"

constexpr int32 kStateVersion = 1;

void toTChar(const char* s, TChar* out, int n) {
  int i = 0;
  for (; s[i] && i < n - 1; ++i) out[i] = (TChar)(unsigned char)s[i];
  out[i] = 0;
}

// =====================================================================================
class ObctProcessor : public AudioEffect {
 public:
  ObctProcessor() { setControllerClass(kControllerUID); }
  static FUnknown* createInstance(void*) { return static_cast<IAudioProcessor*>(new ObctProcessor()); }

  tresult PLUGIN_API initialize(FUnknown* context) SMTG_OVERRIDE {
    const tresult r = AudioEffect::initialize(context);
    if (r != kResultOk) return r;
    addEventInput(STR16("Event In"), 1);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    obct::WaveTables::get();  // build the wavetables now, off the audio thread
    return kResultOk;
  }

  tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs,
                                        int32 numOuts) SMTG_OVERRIDE {
    if (numIns == 0 && numOuts == 1 && outputs[0] == SpeakerArr::kStereo)
      return AudioEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
    return kResultFalse;
  }

  tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) SMTG_OVERRIDE {
    return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
  }

  tresult PLUGIN_API setupProcessing(ProcessSetup& setup) SMTG_OVERRIDE {
    synth_.prepare(setup.sampleRate, setup.maxSamplesPerBlock);
    return AudioEffect::setupProcessing(setup);
  }

  tresult PLUGIN_API setActive(TBool state) SMTG_OVERRIDE {
    if (state) synth_.reset();
    else synth_.allNotesOff();
    return AudioEffect::setActive(state);
  }

  tresult PLUGIN_API process(ProcessData& data) SMTG_OVERRIDE {
    if (data.numSamples <= 0 || data.numOutputs < 1 || !data.outputs ||
        data.outputs[0].numChannels < 2 || !data.outputs[0].channelBuffers32 ||
        !data.outputs[0].channelBuffers32[0] || !data.outputs[0].channelBuffers32[1])
      return kResultOk;
    float* outL = data.outputs[0].channelBuffers32[0];
    float* outR = data.outputs[0].channelBuffers32[1];
    const int32 total = data.numSamples;

    // --- render, splitting the block at each note event for sample-accurate timing ---
    IEventList* events = data.inputEvents;
    const int32 evCount = events ? events->getEventCount() : 0;
    int32 ei = 0;
    Event ev;
    bool have = false;
    auto fetch = [&] {
      have = false;
      if (ei < evCount && events->getEvent(ei, ev) == kResultOk) have = true;
    };
    fetch();

    // Apply automation at its actual sample offset. The previous implementation
    // collapsed every queue to its final value and applied it at block start,
    // which made fast modulation and host automation sound stepped or misplaced.
    IParameterChanges* params = data.inputParameterChanges;
    auto applyParametersAt = [&](int32 offset) {
      if (!params) return;
      const int32 queues = params->getParameterCount();
      for (int32 qi = 0; qi < queues; ++qi) {
        IParamValueQueue* queue = params->getParameterData(qi);
        if (!queue) continue;
        const ParamID pid = queue->getParameterId();
        if (pid >= (ParamID)obct::kNumParams) continue;
        const int32 points = queue->getPointCount();
        for (int32 pi = 0; pi < points; ++pi) {
          int32 pointOffset = 0;
          ParamValue value = 0.0;
          if (queue->getPoint(pi, pointOffset, value) == kResultTrue &&
              pointOffset == offset) {
            synth_.setParam((int)pid,
                            obct::normToPlain((int)pid, (float)value));
          }
        }
      }
    };
    auto nextParameterOffset = [&](int32 after) {
      int32 next = total;
      if (!params) return next;
      const int32 queues = params->getParameterCount();
      for (int32 qi = 0; qi < queues; ++qi) {
        IParamValueQueue* queue = params->getParameterData(qi);
        if (!queue) continue;
        const int32 points = queue->getPointCount();
        for (int32 pi = 0; pi < points; ++pi) {
          int32 pointOffset = 0;
          ParamValue value = 0.0;
          if (queue->getPoint(pi, pointOffset, value) == kResultTrue &&
              pointOffset > after && pointOffset < next)
            next = pointOffset;
        }
      }
      return next;
    };

    int32 pos = 0;
    applyParametersAt(0);
    while (pos < total) {
      while (have && ev.sampleOffset <= pos) {
        handleEvent(ev);
        ++ei;
        fetch();
      }
      const int32 eventEnd = have ? std::max<int32>(pos, std::min<int32>(total, ev.sampleOffset)) : total;
      const int32 paramEnd = nextParameterOffset(pos);
      const int32 end = std::min(eventEnd, paramEnd);
      if (end > pos) {
        synth_.process(outL + pos, outR + pos, end - pos);
        pos = end;
      } else if (paramEnd == pos) {
        applyParametersAt(pos);
      } else if (have && ev.sampleOffset <= pos) {
        continue;
      } else {
        break;
      }
      if (pos < total) applyParametersAt(pos);
    }
    data.outputs[0].silenceFlags = 0;
    return kResultOk;
  }

  tresult PLUGIN_API setState(IBStream* state) SMTG_OVERRIDE {
    if (!state) return kResultFalse;
    IBStreamer s(state, kLittleEndian);
    int32 version = 0, count = 0;
    if (!s.readInt32(version) || version != kStateVersion) return kResultFalse;
    if (!s.readInt32(count) || count < 0 || count > 100000) return kResultFalse;
    for (int32 i = 0; i < count; ++i) {
      int32 id = 0;
      float v = 0.f;
      if (!s.readInt32(id) || !s.readFloat(v)) return kResultFalse;
      synth_.setParam((int)id, v, true);
    }
    return kResultOk;
  }

  tresult PLUGIN_API getState(IBStream* state) SMTG_OVERRIDE {
    if (!state) return kResultFalse;
    IBStreamer s(state, kLittleEndian);
    s.writeInt32(kStateVersion);
    s.writeInt32((int32)obct::kNumParams);
    for (int i = 0; i < obct::kNumParams; ++i) {
      s.writeInt32((int32)i);
      s.writeFloat(synth_.getParam(i));
    }
    return kResultOk;
  }

 private:
  void handleEvent(const Event& e) {
    switch (e.type) {
      case Event::kNoteOnEvent:
        if (e.noteOn.velocity <= 0.f) synth_.noteOff(e.noteOn.pitch);  // some hosts send vel 0 as note-off
        else synth_.noteOn(e.noteOn.pitch, e.noteOn.velocity);
        break;
      case Event::kNoteOffEvent:
        synth_.noteOff(e.noteOff.pitch);
        break;
      default: break;
    }
  }

  obct::Synth synth_;
};

// =====================================================================================
// Parameter that shows real values ("1.20 kHz", "Ladder LP") and maps through the core's curves.
class ObctParam : public Parameter {
 public:
  ObctParam(int idx, const TChar* title, UnitID unit, int32 flags, int32 steps, ParamValue defNorm)
  : Parameter(title, (ParamID)idx, nullptr, defNorm, steps, flags, unit), idx_(idx) {}

  void toString(ParamValue valueNormalized, String128 string) const SMTG_OVERRIDE {
    char buf[64];
    obct::formatParam(idx_, obct::normToPlain(idx_, (float)valueNormalized), buf, 64);
    toTChar(buf, string, 128);
  }

  bool fromString(const TChar* string, ParamValue& valueNormalized) const SMTG_OVERRIDE {
    char buf[128];
    int i = 0;
    for (; string[i] && i < 127; ++i) buf[i] = (char)(string[i] < 128 ? string[i] : '?');
    buf[i] = 0;
    const obct::ParamInfo& p = obct::kParamTable[idx_];
    if (p.choices) {  // match by name (case-insensitive)
      for (int c = 0; c <= p.steps; ++c) {
        const char* a = buf;
        const char* b = p.choices[c];
        while (*a && *b && std::tolower((unsigned char)*a) == std::tolower((unsigned char)*b)) { ++a; ++b; }
        if (!*a && !*b) { valueNormalized = obct::plainToNorm(idx_, p.minV + (float)c); return true; }
      }
    }
    char* endp = nullptr;
    double v = std::strtod(buf, &endp);
    if (endp == buf) return false;
    while (*endp == ' ') ++endp;
    if (*endp == 'k' || *endp == 'K') v *= 1000.0;                       // kHz
    else if (endp[0] == 'm' && endp[1] == 's') v /= 1000.0;              // ms
    else if (*endp == '%' || !std::strcmp(p.units, "pct")) v /= 100.0;   // percent
    valueNormalized = obct::plainToNorm(idx_, (float)v);
    return true;
  }

  ParamValue toPlain(ParamValue n) const SMTG_OVERRIDE { return obct::normToPlain(idx_, (float)n); }
  ParamValue toNormalized(ParamValue p) const SMTG_OVERRIDE { return obct::plainToNorm(idx_, (float)p); }

 private:
  int idx_;
};

class ObctController : public EditControllerEx1, public IMidiMapping {
 public:
  static FUnknown* createInstance(void*) { return static_cast<IEditController*>(new ObctController()); }

  tresult PLUGIN_API initialize(FUnknown* context) SMTG_OVERRIDE {
    const tresult r = EditController::initialize(context);
    if (r != kResultOk) return r;

    for (int g = 0; g < obct::kNumGroups; ++g) {
      String128 name;
      toTChar(obct::kGroupNames[g], name, 128);
      addUnit(new Unit(name, (UnitID)(g + 1), kRootUnitId));
    }
    for (int i = 0; i < obct::kNumParams; ++i) {
      const obct::ParamInfo& p = obct::kParamTable[i];
      String128 title;
      toTChar(p.name, title, 128);
      int32 flags = ParameterInfo::kCanAutomate;
      if (p.flags & 1) flags |= ParameterInfo::kIsHidden;
      if (p.choices) flags |= ParameterInfo::kIsList;
      parameters.addParameter(new ObctParam(i, title, (UnitID)(p.group + 1), flags, p.steps,
                                              obct::plainToNorm(i, p.defV)));
    }
    return kResultOk;
  }

  tresult PLUGIN_API setComponentState(IBStream* state) SMTG_OVERRIDE {
    if (!state) return kResultFalse;
    IBStreamer s(state, kLittleEndian);
    int32 version = 0, count = 0;
    if (!s.readInt32(version) || version != kStateVersion) return kResultFalse;
    if (!s.readInt32(count) || count < 0 || count > 100000) return kResultFalse;
    for (int32 i = 0; i < count; ++i) {
      int32 id = 0;
      float v = 0.f;
      if (!s.readInt32(id) || !s.readFloat(v)) return kResultFalse;
      if (id >= 0 && id < obct::kNumParams) setParamNormalized((ParamID)id, obct::plainToNorm(id, v));
    }
    return kResultOk;
  }

  // MIDI controllers -> parameters (VST3 delivers them as parameter changes, not events)
  tresult PLUGIN_API getMidiControllerAssignment(int32 busIndex, int16 /*channel*/, CtrlNumber number,
                                                 ParamID& id) SMTG_OVERRIDE {
    if (busIndex != 0) return kResultFalse;
    switch (number) {
      case 1:   id = obct::P_ModWheel;     return kResultTrue;  // CC1
      case 64:  id = obct::P_SustainPedal; return kResultTrue;  // CC64
      case 128: id = obct::P_Aftertouch;   return kResultTrue;  // channel pressure
      case 129: id = obct::P_PitchBend;    return kResultTrue;  // pitch bend
      default:  return kResultFalse;
    }
  }

  OBJ_METHODS(ObctController, EditControllerEx1)
  DEFINE_INTERFACES
    DEF_INTERFACE(IMidiMapping)
  END_DEFINE_INTERFACES(EditControllerEx1)
  DELEGATE_REFCOUNT(EditControllerEx1)
};

}  // namespace

// =====================================================================================
// Factory
BEGIN_FACTORY_DEF(OBCT_VENDOR_NAME, "https://example.com/obct", "mailto:obct@example.com")

  DEF_CLASS2(INLINE_UID_FROM_FUID(kProcessorUID), PClassInfo::kManyInstances, kVstAudioEffectClass, OBCT_PLUGIN_NAME,
             Vst::kDistributable, Vst::PlugType::kInstrumentSynth, OBCT_VERSION_STR, kVstVersionString,
             ObctProcessor::createInstance)

  DEF_CLASS2(INLINE_UID_FROM_FUID(kControllerUID), PClassInfo::kManyInstances, kVstComponentControllerClass,
             OBCT_PLUGIN_NAME " Controller", 0, "", OBCT_VERSION_STR, kVstVersionString, ObctController::createInstance)

END_FACTORY

// =====================================================================================
// Module entry points as defined by the VST3 spec for Linux-style bundles
// (Contents/<arch>-<os>/<name>.so). Defined here rather than linking the SDK's linuxmain.cpp
// so the module has no dependency on the SDK's platform detection beyond fplatform.h.
extern "C" {
__attribute__((visibility("default"))) bool ModuleEntry(void* /*sharedLibraryHandle*/) { return true; }
__attribute__((visibility("default"))) bool ModuleExit(void) { return true; }
}
