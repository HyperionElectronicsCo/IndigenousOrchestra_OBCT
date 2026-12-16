#include "obct_branding.h"
#include "obct_synth.h"
#include "obct_panel.h"
#include <clap/clap.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {
constexpr char kId[] = "com.hyperionelectronics.obct";
struct Instance {
  const clap_host_t *host = nullptr;
  obct::Synth synth;
  std::atomic<float> panelValues[obct::kNumParams];
  bool active = false;
  Instance() {
    for (int i = 0; i < obct::kNumParams; ++i)
      panelValues[i].store(obct::kParamTable[i].defV, std::memory_order_relaxed);
  }
};

bool writeBytes(const clap_ostream_t *s, const void *p, uint64_t n) {
  auto b = static_cast<const uint8_t *>(p);
  while (n) { auto k = s->write(s, b, n); if (k <= 0) return false; b += k; n -= static_cast<uint64_t>(k); }
  return true;
}
bool readBytes(const clap_istream_t *s, void *p, uint64_t n) {
  auto b = static_cast<uint8_t *>(p);
  while (n) { auto k = s->read(s, b, n); if (k <= 0) return false; b += k; n -= static_cast<uint64_t>(k); }
  return true;
}
void event(Instance *x, const clap_event_header_t *h) {
  if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
  if ((h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF) && h->size >= sizeof(clap_event_note_t)) {
    auto e = reinterpret_cast<const clap_event_note_t *>(h);
    if (e->key < 0 || e->key > 127) return;
    if (h->type == CLAP_EVENT_NOTE_ON && e->velocity > 0) x->synth.noteOn(e->key, static_cast<float>(e->velocity));
    else x->synth.noteOff(e->key);
  } else if (h->type == CLAP_EVENT_PARAM_VALUE && h->size >= sizeof(clap_event_param_value_t)) {
    auto e = reinterpret_cast<const clap_event_param_value_t *>(h);
    if (e->param_id < obct::kNumParams) {
      const int id = static_cast<int>(e->param_id);
      const float value = static_cast<float>(e->value);
      x->synth.setParam(id, value);
      x->panelValues[id].store(value, std::memory_order_relaxed);
    }
  } else if (h->type == CLAP_EVENT_MIDI && h->size >= sizeof(clap_event_midi_t)) {
    auto e = reinterpret_cast<const clap_event_midi_t *>(h);
    uint8_t st=e->data[0]&0xF0, a=e->data[1], b=e->data[2];
    if (st==0x90 && b) x->synth.noteOn(a,b/127.f);
    else if (st==0x80 || (st==0x90 && !b)) x->synth.noteOff(a);
    else if (st==0xB0 && a==1) x->synth.setParam(obct::P_ModWheel,b/127.f);
    else if (st==0xB0 && a==64) x->synth.setParam(obct::P_SustainPedal,b>=64?1.f:0.f);
    else if (st==0xE0) x->synth.setParam(obct::P_PitchBend,((int(a)|(int(b)<<7))-8192)/8192.f);
    else if (st==0xD0) x->synth.setParam(obct::P_Aftertouch,a/127.f);
  }
}
bool init(const clap_plugin_t *) { return true; }
void destroy(const clap_plugin_t *p) { delete static_cast<Instance *>(p->plugin_data); delete p; }
bool activate(const clap_plugin_t *p,double sr,uint32_t,uint32_t block) {
  auto x=static_cast<Instance *>(p->plugin_data); if(sr<8000||sr>384000||!block)return false;
  x->synth.prepare(sr,static_cast<int>(block)); x->active=true; return true;
}
void deactivate(const clap_plugin_t *p) { static_cast<Instance *>(p->plugin_data)->active=false; }
bool start(const clap_plugin_t *) { return true; }
void stop(const clap_plugin_t *) {}
void reset(const clap_plugin_t *p) { static_cast<Instance *>(p->plugin_data)->synth.reset(); }
clap_process_status process(const clap_plugin_t *p,const clap_process_t *q) {
  auto x=static_cast<Instance *>(p->plugin_data);
  // Hosts may issue a zero-frame flush or a transient process call while
  // activating/deactivating. Those are not fatal plugin errors: reporting
  // CLAP_PROCESS_ERROR makes several hosts stop the instance permanently.
  if (!x || !q || !x->active || q->frames_count == 0)
    return CLAP_PROCESS_CONTINUE;
  if (q->audio_outputs_count < 1 || !q->audio_outputs ||
      q->audio_outputs[0].channel_count < 2 || !q->audio_outputs[0].data32 ||
      !q->audio_outputs[0].data32[0] || !q->audio_outputs[0].data32[1])
    return CLAP_PROCESS_CONTINUE;
  float *l=q->audio_outputs[0].data32[0],*r=q->audio_outputs[0].data32[1];
  auto evs=q->in_events; uint32_t count=evs?evs->size(evs):0,ei=0,pos=0;
  while(pos<q->frames_count) {
    const clap_event_header_t *e=nullptr;
    while(evs&&ei<count) { e=evs->get(evs,ei); if(!e||e->time>pos)break; event(x,e); ++ei; }
    e=(evs&&ei<count)?evs->get(evs,ei):nullptr;
    uint32_t end=e?std::min(q->frames_count,e->time):q->frames_count;
    if(end<=pos) { if(e){event(x,e);++ei;continue;} break; }
    x->synth.process(l+pos,r+pos,static_cast<int>(end-pos)); pos=end;
  }
  q->audio_outputs[0].constant_mask=0; return CLAP_PROCESS_CONTINUE;
}
uint32_t audioCount(const clap_plugin_t *,bool input){return input?0u:1u;}
bool audioInfo(const clap_plugin_t *,uint32_t i,bool input,clap_audio_port_info_t *v){
  if(input||i||!v)return false; std::memset(v,0,sizeof(*v));v->id=0;
  std::snprintf(v->name,sizeof(v->name),"Stereo Out");v->flags=CLAP_AUDIO_PORT_IS_MAIN;
  v->channel_count=2;v->port_type=CLAP_PORT_STEREO;return true;
}
const clap_plugin_audio_ports_t audioExt={audioCount,audioInfo};
uint32_t noteCount(const clap_plugin_t *,bool input){return input?1u:0u;}
bool noteInfo(const clap_plugin_t *,uint32_t i,bool input,clap_note_port_info_t *v){
  if(!input||i||!v)return false;std::memset(v,0,sizeof(*v));v->id=0;
  std::snprintf(v->name,sizeof(v->name),"MIDI In");
  v->supported_dialects=CLAP_NOTE_DIALECT_CLAP|CLAP_NOTE_DIALECT_MIDI;
  v->preferred_dialect=CLAP_NOTE_DIALECT_CLAP;return true;
}
const clap_plugin_note_ports_t noteExt={noteCount,noteInfo};
uint32_t paramCount(const clap_plugin_t *){return obct::kNumParams;}
bool paramInfo(const clap_plugin_t *,uint32_t id,clap_param_info_t *v){
  if(!v||id>=obct::kNumParams)return false;const auto &p=obct::kParamTable[id];
  std::memset(v,0,sizeof(*v));v->id=id;std::snprintf(v->name,sizeof(v->name),"%s",p.name);
  std::snprintf(v->module,sizeof(v->module),"%s",obct::kGroupNames[p.group]);
  v->flags=CLAP_PARAM_IS_AUTOMATABLE;if(p.flags&1)v->flags|=CLAP_PARAM_IS_HIDDEN;
  if(p.steps>0)v->flags|=CLAP_PARAM_IS_STEPPED;if(p.choices)v->flags|=CLAP_PARAM_IS_ENUM;
  v->min_value=p.minV;v->max_value=p.maxV;v->default_value=p.defV;return true;
}
bool paramValue(const clap_plugin_t *p,clap_id id,double *v){
  if(!v||id>=obct::kNumParams)return false;*v=static_cast<Instance *>(p->plugin_data)->synth.getParam(id);return true;
}
bool paramText(const clap_plugin_t *,clap_id id,double value,char *out,uint32_t cap){
  if(id>=obct::kNumParams||!out||!cap)return false;
  obct::formatParam(static_cast<int>(id),static_cast<float>(value),out,cap);return true;
}
bool paramParse(const clap_plugin_t *,clap_id id,const char *s,double *v){
  if(id>=obct::kNumParams||!s||!v)return false;const auto &p=obct::kParamTable[id];
  if(p.choices)for(int i=0;i<=p.steps;++i)if(!std::strcmp(s,p.choices[i])){*v=p.minV+i;return true;}
  char *end=nullptr;double n=std::strtod(s,&end);if(end==s)return false;
  *v=std::max<double>(p.minV,std::min<double>(p.maxV,n));return true;
}
void paramFlush(const clap_plugin_t *p,const clap_input_events_t *es,const clap_output_events_t *){
  auto x=static_cast<Instance *>(p->plugin_data);if(es)for(uint32_t i=0;i<es->size(es);++i)event(x,es->get(es,i));
}
const clap_plugin_params_t paramsExt={paramCount,paramInfo,paramValue,paramText,paramParse,paramFlush};
bool saveState(const clap_plugin_t *p,const clap_ostream_t *s){
  auto x=static_cast<Instance *>(p->plugin_data);uint32_t ver=1,n=obct::kNumParams;
  if(!writeBytes(s,&ver,4)||!writeBytes(s,&n,4))return false;
  for(int i=0;i<obct::kNumParams;++i){float v=x->synth.getParam(i);if(!writeBytes(s,&v,4))return false;}return true;
}
bool loadState(const clap_plugin_t *p,const clap_istream_t *s){
  auto x=static_cast<Instance *>(p->plugin_data);uint32_t ver=0,n=0;
  if(!readBytes(s,&ver,4)||ver!=1||!readBytes(s,&n,4)||n!=obct::kNumParams)return false;
  float v[obct::kNumParams];if(!readBytes(s,v,sizeof(v)))return false;
  for(int i=0;i<obct::kNumParams;++i) {
    x->synth.setParam(i,v[i],true);
    x->panelValues[i].store(v[i], std::memory_order_relaxed);
  }
  if(x->host&&x->host->request_callback)x->host->request_callback(x->host);return true;
}

const clap_plugin_state_t stateExt={saveState,loadState};

// Host bridge for the branded OBCT panel. This is deliberately a separate extension:
// Android has no standard CLAP native-window API, so an Android host can render the
// same RGBA framebuffer into its own surface while retaining normal CLAP parameter
// events for automation and thread-safe parameter changes.
struct ObctPanelExt {
  void (*get_size)(const clap_plugin_t *, uint32_t *, uint32_t *);
  bool (*render_rgba)(const clap_plugin_t *, uint32_t *, uint64_t);
  uint32_t (*parameter_count)(const clap_plugin_t *);
  bool (*parameter_info)(const clap_plugin_t *, uint32_t, clap_param_info_t *);
  bool (*parameter_value)(const clap_plugin_t *, uint32_t, double *);
  bool (*hit_test)(const clap_plugin_t *, double, double, uint32_t *);
  bool (*value_from_drag)(const clap_plugin_t *, uint32_t, double, double, double *);
};
void panelSize(const clap_plugin_t *, uint32_t *w, uint32_t *h) {
  if (w) *w = static_cast<uint32_t>(obct::panel::kWidth);
  if (h) *h = static_cast<uint32_t>(obct::panel::kHeight);
}
bool panelRender(const clap_plugin_t *p, uint32_t *pixels, uint64_t capacity) {
  if (!p || !pixels || capacity < static_cast<uint64_t>(obct::panel::kWidth) *
                                      static_cast<uint64_t>(obct::panel::kHeight))
    return false;
  auto *x = static_cast<Instance *>(p->plugin_data);
  float values[obct::kNumParams];
  for (int i = 0; i < obct::kNumParams; ++i)
    values[i] = x->panelValues[i].load(std::memory_order_relaxed);
  obct::panel::render(pixels, values);
  return true;
}
uint32_t panelParamCount(const clap_plugin_t *) { return obct::kNumParams; }
bool panelParamInfo(const clap_plugin_t *p, uint32_t id, clap_param_info_t *v) {
  return paramInfo(p, id, v);
}
bool panelParamValue(const clap_plugin_t *p, uint32_t id, double *v) {
  if (!p || !v || id >= obct::kNumParams) return false;
  *v = static_cast<Instance *>(p->plugin_data)->panelValues[id].load(std::memory_order_relaxed);
  return true;
}

bool panelHitTest(const clap_plugin_t *, double x, double y, uint32_t *paramId) {
  if (!paramId || x < 0.0 || y < 0.0 ||
      x >= obct::panel::kWidth || y >= obct::panel::kHeight) return false;
  auto hit = [&](int cx, int top, int id) {
    const double dx = x - static_cast<double>(cx);
    const double dy = y - static_cast<double>(top + 21);
    if (dx * dx + dy * dy > 22.0 * 22.0) return false;
    *paramId = static_cast<uint32_t>(id);
    return true;
  };
  const int oscIds[6] = {obct::P_Osc1Level, obct::P_Osc1Pos, obct::P_Osc1Coarse,
                         obct::P_Osc1Fine, obct::P_Osc1Warp, obct::P_Osc1Detune};
  const int oscW = (obct::panel::kWidth - 36 - 28) / 3;
  const int oscCol = (oscW - 24) / 3;
  for (int o = 0; o < 3; ++o) {
    const int cardX = 18 + o * (oscW + 14);
    for (int k = 0; k < 6; ++k)
      if (hit(cardX + 12 + oscCol / 2 + (k % 3) * oscCol,
              74 + 66 + (k / 3) * 80, oscIds[k] + o * obct::kOscStride)) return true;
  }
  const int rowB = 74 + 232 + 14;
  const int filterW = 392, filterCol = (filterW - 24) / 4;
  const int filterIds[4] = {obct::P_F1Cutoff, obct::P_F1Res, obct::P_F1Drive, obct::P_F1Keytrack};
  for (int f = 0; f < 2; ++f) {
    const int cardX = 18 + f * (filterW + 14);
    for (int k = 0; k < 4; ++k)
      if (hit(cardX + 12 + filterCol / 2 + k * filterCol, rowB + 34,
              filterIds[k] + f * obct::kFiltStride)) return true;
  }
  const int env1X = 18 + 2 * (filterW + 14);
  const int envW = obct::panel::kWidth - 36 - 28 - 2 * filterW;
  const int envCol = (envW - 24) / 4;
  for (int k = 0; k < 4; ++k)
    if (hit(env1X + 12 + envCol / 2 + k * envCol, rowB + 34,
            obct::P_Env1Attack + k)) return true;

  const int rowC = rowB + 130 + 14;
  for (int k = 0; k < 4; ++k)
    if (hit(18 + 12 + envCol / 2 + k * envCol, rowC + 34,
            obct::P_Env2Attack + k)) return true;
  const int fxX = 18 + 352 + 14 + 440 + 14;
  const int fxW = obct::panel::kWidth - 36 - 28 - 352 - 440;
  const int fxCol = (fxW - 24) / 5;
  const int fxIds[5] = {obct::P_DlyTime, obct::P_DlyFeedback, obct::P_DlyMix,
                        obct::P_RevSize, obct::P_RevMix};
  for (int k = 0; k < 5; ++k)
    if (hit(fxX + 12 + fxCol / 2 + k * fxCol, rowC + 34, fxIds[k])) return true;
  return false;
}
bool panelValueFromDrag(const clap_plugin_t *, uint32_t id, double startValue,
                        double deltaY, double *result) {
  if (!result || id >= obct::kNumParams) return false;
  const auto &param = obct::kParamTable[id];
  const float start = obct::clampf(static_cast<float>(startValue), param.minV, param.maxV);
  const float normalized = obct::clampf(obct::plainToNorm(static_cast<int>(id), start) -
                                        static_cast<float>(deltaY / 180.0), 0.0f, 1.0f);
  *result = obct::normToPlain(static_cast<int>(id), normalized);
  return true;
}
const ObctPanelExt panelExt = {
  panelSize, panelRender, panelParamCount, panelParamInfo, panelParamValue,
  panelHitTest, panelValueFromDrag
};

const void *getExt(const clap_plugin_t *,const char *id){
  if(!std::strcmp(id,CLAP_EXT_AUDIO_PORTS))return &audioExt;
  if(!std::strcmp(id,CLAP_EXT_NOTE_PORTS))return &noteExt;
  if(!std::strcmp(id,CLAP_EXT_PARAMS))return &paramsExt;
  if(!std::strcmp(id,CLAP_EXT_STATE))return &stateExt;
  if(!std::strcmp(id,"com.hyperionelectronics.obct.panel/1"))return &panelExt;
  return nullptr;
}
void mainThread(const clap_plugin_t *){}
const char *const features[]={CLAP_PLUGIN_FEATURE_INSTRUMENT,CLAP_PLUGIN_FEATURE_SYNTHESIZER,CLAP_PLUGIN_FEATURE_STEREO,nullptr};
const clap_plugin_descriptor_t desc={CLAP_VERSION,kId,OBCT_PLUGIN_NAME,OBCT_VENDOR_NAME,
 "https://github.com/HyperionElectronicsCo/IndigenousOrchestra_OBCT","","",OBCT_VERSION_STR,
 "Three-oscillator wavetable instrument with filters, modulation and effects.",features};
const clap_plugin_t pluginTemplate={&desc,nullptr,init,destroy,activate,deactivate,start,stop,reset,process,getExt,mainThread};
const clap_plugin_t *create(const clap_plugin_factory_t *,const clap_host_t *host,const char *id){
  if(!host||std::strcmp(id,kId))return nullptr;auto x=new(std::nothrow) Instance();if(!x)return nullptr;
  x->host=host;auto p=new(std::nothrow) clap_plugin_t(pluginTemplate);if(!p){delete x;return nullptr;}p->plugin_data=x;return p;
}
uint32_t factoryCount(const clap_plugin_factory_t *){return 1;}
const clap_plugin_descriptor_t *factoryDesc(const clap_plugin_factory_t *,uint32_t i){return i?nullptr:&desc;}
const clap_plugin_t *factoryCreate(const clap_plugin_factory_t *f,const clap_host_t *h,const char *id){return create(f,h,id);}
const clap_plugin_factory_t factory={factoryCount,factoryDesc,factoryCreate};
bool entryInit(const char *){return true;} void entryDeinit(){}
const void *entryFactory(const char *id){return !std::strcmp(id,CLAP_PLUGIN_FACTORY_ID)?&factory:nullptr;}
}
extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry={CLAP_VERSION,entryInit,entryDeinit,entryFactory};
