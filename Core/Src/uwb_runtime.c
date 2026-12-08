#include "mul_antenna_offset.h"
/* SPDX-License-Identifier: MIT */
#include "uwb_runtime.h"
#if MUL_UNIVERSAL
#include "app_config.h"
#if !MUL_UWB_ONLY
#error "Universal runtime image requires UWB-only safety policy"
#endif
#include "main.h"
#include "mul_ads_radio.h"
#include "mul_hybrid_radio.h"
#include "mul_replay.h"
#include "deca_device_api.h"
#include "epuck_link.h"
#include "usb_console.h"
#include "esp_link.h"
#include <stdio.h>
#include <string.h>
static uwb_config_t current,saved,active;
static uint32_t generation;
static bool savedValid,started,initialized,radioTouched,applied,loadedAtBoot,durabilityKnown;
#define TLM_CAPACITY 4u
#define TLM_LENGTH MUL_TLM_LINE
static char telemetry[TLM_CAPACITY][TLM_LENGTH];
static unsigned head,tail,count,highWater;
static bool telemetryEssential[TLM_CAPACITY],wifiEssential[TLM_CAPACITY];
static uint32_t dropped,accepted,telemetrySequence,lastIdleReport;
static uint64_t telemetryEpoch;
static char wifiQueue[TLM_CAPACITY][TLM_LENGTH];
static uint32_t wifiQueuedAt[TLM_CAPACITY],wifiDrops,wifiExpired,wifiHandoff;
static unsigned wifiHead,wifiTail,wifiCount,wifiHigh;
static unsigned display,displayIndex;
static uwb_config_t displayConfig;
static const char *displayState;
static bool displayBoot;
static uint32_t displayGeneration;
static bool displayStats;
static const char *const help_commands[]={
  "=== E-PUCK STM32 COMMANDS ===",
  "",
  "General",
  "  - help [topic]              Show commands or topic details",
  "  - show / status             Settings and RF operation state",
  "",
  "UWB configuration",
  "  - cfg show                  Show current configuration",
  "  - cfg set <field> <value>    Change and save a setting",
  "  - cfg help                  List configuration options",
  "  - plan show|init|use|set     Generated ranging plan (RF OFF edits)",
  "  - on / off                  Enable RF; retain selected mode",
  "  - mode / role / addr        Selection, protocol role and address",
  "",
  "UWB diagnostics",
  "  - hybrid status|diag|frames  Reception diagnostics; hybrid ar for responder",
  "  - sync status               Listen-mode synchronization state",
  "  - diag reset                Reset idle diagnostic counters",
  "",
  "Peers",
  "  - peer list|help             Show peers or management commands",
  "",
  "Telemetry",
  "  - tlm status|next            Show queues or retrieve one sample",
  "",
  "Robot safety",
  "  - help safety               Stop command and robot restrictions",
  "",
  "More information",
  "  - help config|hybrid|peers|telemetry|safety|all",
};
static const char *const help_config[]={
  "=== UWB CONFIGURATION ===",
  "  - show / status / save      Canonical settings/state/autosave alias",
  "  - on / off                  Persist RF enable, retain selected mode",
  "  - mode <name>               Select mode without enabling RF",
  "  - role rlr                  Passive hybrid; stops incompatible TX mode",
  "  - addr <id>, reference <id>, follower <id>  Independent identities",
  "  - cal show|on|off            ADS correction only; preserve raw values",
  "  - role standalone leaves the passive protocol before twr/beacon",
  "  - ref/follower TX roles are unsupported on this STM32 image",
  "  - cfg show [active|current|saved|defaults]  Read settings",
  "  - cfg set <field> <value>    Validate, activate and save one change",
  "  - cfg load                  Activate last valid saved settings",
  "  - cfg revert                Legacy alias for cfg load",
  "  - cfg save / cfg apply      Legacy aliases; set already saves",
  "  - cfg defaults              Replace settings with factory values",
  "",
  "Fields and valid values (names and enum values are case-insensitive)",
  "  - address (alias node), peer: decimal or 0x00..0xff; distinct IDs",
  "  - identity: standalone | alr | rlr (metadata only)",
  "  - mode: off | twr | beacon | listen | hybrid | hybrid_static",
  "  - rf_enabled: on | off; legacy cfg set mode also selects role/RF",
  "  - role: responder | initiator (ADS setting, not an ALR TDMA role)",
  "  - interval_ms: 250..60000; primary-peer transaction interval",
  "  - phy: mixed only; channel5, 6.8Mbps, code9, preamble128",
  "  - reference, follower: distinct legacy TDMA IDs 0..254",
  "  - tx_ant_dtu, rx_ant_dtu: 0..65535; hardware antenna delays",
  "  - antenna_offset_mm: signed absolute baseline offset; requires RF OFF",
  "  - calibration: off | on; correction_mm: -10000..10000",
  "  - verbosity: quiet | normal | debug; debug includes raw ADS timestamps",
  "  - telemetry, wifi, samples: off | on; see help telemetry",
  "  - telemetry_ms: 1000..60000; telemetry_format: compact only",
  "  - cfg roster show/set id0 id1 [..id7]; schedule changes require RF OFF",
  "  - plan init [tdma]/mode tdma/show/use on|off; alrs/rlrs IDs",
  "  - TDMA: plan set kalman_budget_ms|twr_window_ms N",
  "  - plan set aa|ar|ff on|off; aa_millihz|ar_millihz 0..10000",
  "  - plan set slot_ms|cycle_ms|lead_us|process_us|air_us|guard_us N",
  "  - plan set aa_start_delay_us N (AA windows only; 0 restores codec2/3)",
  "  - plan set reply_ms 5|10|20; util_percent 10..80; revision N",
  "  - plan set policy fair|freshness; aa_priority|ar_priority 0..255",
  "  - Generated plans receive RF4; AR replies only in assigned responder slots",
  "  - slot_ms: compat 10/50/500; experimental numerical; cycle_ms 100..2000",
  "  - profile experimental: tx_lead_us, rx_budget_us, airtime_us, guard_us",
  "  - alr_alr_twr: on/off; experimental budgets are hardware-unverified",
  "  - twr_reply_ms:20/10/5; experimental RF-OFF; default20",
  "",
  "Persistence and calibration",
  "  - Settings are persistent; each changed field restarts UWB.",
  "  - Unchanged values do not write flash; reboot and cfg show to verify.",
  "  - Antenna/primary-peer changes disable pair calibration; refit first.",
  "  - Calibrated range = raw + correction_mm/1000; raw stays available.",
  "  - Active hybrid needs role rlr, distinct RLR ID and both ALR peers.",
  "  - Factory: mode off; address 0x00, peer 0x01; provision unique IDs.",
  "  - cfg show defaults lists factory settings without changing anything.",
  "",
  "Examples (inspect current settings first; keep calibrated primary peer)",
  "  - cfg set address 0x8d",
  "  - cfg set mode hybrid",
  "  - cfg set verbosity quiet",
};
static const char *const help_hybrid[]={
  "=== PASSIVE HYBRID UWB ===",
  "  - cfg set mode hybrid       Passive RLR; receiver rate stays unknown",
  "  - cfg set mode hybrid_static  Stationary-only rate experiment",
  "  - hybrid status             Counts, freshness and last observation",
  "  - hybrid diag               Frame/rejection/model counters",
  "  - hybrid frames             Last 34/74/84-byte RX snapshots",
  "  - hybrid frequency          Optional raw carrier/CIA frequency samples",
  "  - diag reset                Reset counters only when no TWR audit active",
  "  - sync status               Separate listen-mode arrival models",
  "",
  "Interpretation",
  "  - status 0=no_relation, 1=no_rate, 2=stale_rate, 3=inconsistent,",
  "    4=available; last_status is historical, not current freshness.",
  "  - capture_age: invalid or >15ms RX-to-service age; 65535=invalid.",
  "  - available: decoded follower publication, not local TDoA validity.",
  "  - missing_twr: no expected prior stage; loss/reorder/duplicates possible.",
  "  - delay_ms: age of inter-ALR propagation measurement at follower TX.",
  "  - Frame slots are independent captures, not one complete exchange.",
  "  - Frequency capture needs an opt-in build; it never validates rate.",
  "  - RLR transmits only assigned AR replies; inter-ALR TWR is separate.",
  "  - Unknown receiver rate forbids metric TDoA in ordinary hybrid.",
  "  - Two ALRs alone cannot give a unique unconstrained 2D position.",
};
static const char *const help_peers[]={
  "=== UWB PEERS ===",
  "  - peer list                 List saved peers, enable state and intervals",
  "  - peer stats                Per-peer statistics in active twr mode",
  "  - peer add <id>             Add a peer using current interval",
  "  - peer remove <id>          Remove a peer; keep at least one",
  "  - peer enable <id>          Include a configured peer",
  "  - peer disable <id>         Retain settings but exclude that peer",
  "  - peer interval <id> <ms>   Set interval, 250..60000ms",
  "  - peer help                 Show this topic",
  "",
  "Constraints",
  "  - IDs: decimal or 0x00..0xff; no self/duplicate; maximum eight peers.",
  "  - Changes validate, activate and save automatically.",
  "  - First peer is primary; replacing/removing it disables calibration.",
  "  - For hybrid, add/enable 0x84 and 0x85; keep calibrated primary.",
  "  - Extra peers do not extend the current two-ALR TDMA protocol.",
};
static const char *const help_telemetry[]={
  "=== UWB TELEMETRY ===",
  "  - cfg set telemetry on|off  Enable/disable bounded telemetry queues",
  "  - cfg set wifi on|off       Enable/disable optional UART3 forwarding",
  "  - cfg set telemetry_ms <ms> Set summary interval, 1000..60000ms",
  "  - cfg set samples on|off    Include detailed ADS/beacon samples",
  "  - cfg set telemetry_format compact  Existing wire-format setting",
  "  - cfg set verbosity quiet|normal|debug  Optional USB diagnostics",
  "  - tlm status                Separate USB/Wi-Fi depths, drops and faults",
  "  - tlm next                  Retrieve one queued USB record, or empty",
  "",
  "Output",
  "  - UWB1/UWB2 compatibility retained; hybrid records use UWB3.",
  "  - Hybrid raw records need telemetry on; samples does not gate them.",
  "  - Each queue holds four records; slow/unconsumed readers cause drops.",
  "  - Cumulative queue drops alone are not RF/Wi-Fi packet-loss rates.",
  "  - Wi-Fi does not authorize motors; help does not stop UART forwarding.",
};
static const char *const help_safety[]={
  "=== ROBOT SAFETY (UWB-ONLY IMAGE) ===",
  "Robot commands below must be entered in UPPERCASE (legacy parser).",
  "  - stop                      Stop/disarm; wait for acknowledgement",
  "  - motor_status              Inspect motor/safety state",
  "  - stream_status             Inspect robot sensor-stream state",
  "  - link_status               Inspect e-puck communication state",
  "",
  "Restrictions",
  "  - Arming, movement and sensor-stream changes are prohibited.",
  "  - Read-only UWB help/configuration/diagnostics remain permitted.",
  "  - Settings changes require startup grace and confirmed safe state.",
  "  - Wait 2s; if rejected, stop and verify motor/stream/link status.",
  "  - Heartbeat, watchdog, UART faults and safe shutdown remain active.",
  "  - No UWB mode, identity or help command grants motor authorization.",
  "  - Optional UWB text pauses during help; errors and safety still report.",
};
typedef struct {const char *name;const char *const *lines;unsigned count;} help_topic_t;
#define HELP_TOPIC(name) {#name,help_##name,sizeof(help_##name)/sizeof(*help_##name)}
static const help_topic_t helpTopics[]={HELP_TOPIC(commands),HELP_TOPIC(config),
 HELP_TOPIC(hybrid),HELP_TOPIC(peers),HELP_TOPIC(telemetry),HELP_TOPIC(safety)};
#undef HELP_TOPIC
static unsigned helpPage;
static bool helpAll;
bool uwb_runtime_help_active(void) {return display==1;}
static void help_start(const char *topic) {
 if(!topic)topic="commands";
 if(!strcmp(topic,"cfg"))topic="config";
 if(!strcmp(topic,"peer"))topic="peers";
 if(!strcmp(topic,"tlm"))topic="telemetry";
 helpAll=!strcmp(topic,"all");
 for(unsigned i=0;i<sizeof(helpTopics)/sizeof(*helpTopics);i++)
   if(helpAll||!strcmp(topic,helpTopics[i].name)){helpPage=i;display=1;displayIndex=0;return;}
 display=0;
 usb_console_write("ERR help topic; use config, hybrid, peers, telemetry, safety or all");
}
const uwb_config_t *uwb_runtime_active(void) {return &active;}
/* Preserve FIFO sequence order. An essential observation can evict the oldest
 * optional record, but optional traffic can never displace an observation.
 * At most three fixed-size copies; no waits, allocation or radio operations. */
static void telemetry_enqueue(char queue[TLM_CAPACITY][TLM_LENGTH],bool essential[],
 uint32_t *at,unsigned *h,unsigned *t,unsigned *n,unsigned *high,uint32_t *drops,
 const char *line,bool important) {
  if(*n==TLM_CAPACITY) {
    unsigned victim=0;
    if(important)while(victim<*n&&essential[(*t+victim)%TLM_CAPACITY])victim++;
    if(!important||victim==*n){(*drops)++;return;}
    for(unsigned i=victim;i+1<*n;i++) {
      unsigned dst=(*t+i)%TLM_CAPACITY,src=(*t+i+1)%TLM_CAPACITY;
      memcpy(queue[dst],queue[src],TLM_LENGTH);essential[dst]=essential[src];
      if(at)at[dst]=at[src];
    }
    *h=(*h+TLM_CAPACITY-1)%TLM_CAPACITY;(*n)--;(*drops)++;
  }
  memcpy(queue[*h],line,TLM_LENGTH);essential[*h]=important;
  if(at)at[*h]=HAL_GetTick();
  *h=(*h+1)%TLM_CAPACITY;(*n)++;if(*n>*high)*high=*n;
}
#if MUL_TDOA_REPLAY
static void replayPut(uint8_t *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;i++)p[i]=(uint8_t)(v>>(8*i));}
bool uwb_runtime_replay_emit(const uint8_t blob[MUL_REPLAY_BYTES],uint32_t id,uint32_t loss,unsigned part) {
 if(!active.telemetry||part>=MUL_REPLAY_PARTS)return false;
 // Leave two normal queue slots available; diagnostics never evict essential data.
 if(active.wifi?wifiCount>=TLM_CAPACITY-2:count>=TLM_CAPACITY-2)return false;
 uint8_t b[152]={0x4d,0x54,3,15,(uint8_t)active.node,255,2,(uint8_t)active.mode,2,0,1,3};
 replayPut(b+12,telemetrySequence++,4);replayPut(b+16,telemetryEpoch,8);replayPut(b+24,id,4);replayPut(b+28,loss,4);
 replayPut(b+32,(uint32_t)blob[4]|(uint32_t)blob[5]<<8|(uint32_t)blob[6]<<16|(uint32_t)blob[7]<<24,4);replayPut(b+36,HAL_GetTick(),4);
 b[40]=(uint8_t)part;b[41]=MUL_REPLAY_PARTS;replayPut(b+42,MUL_REPLAY_BYTES,2);replayPut(b+44,mulReplayDigest(blob,MUL_REPLAY_BYTES),4);
 unsigned at=part*MUL_REPLAY_PART_BYTES,n=MUL_REPLAY_BYTES-at;if(n>MUL_REPLAY_PART_BYTES)n=MUL_REPLAY_PART_BYTES;
 b[48]=(uint8_t)n;b[49]=blob[2];memcpy(b+50,blob+at,n);replayPut(b+150,mulTelemetryCrc(b,150),2);
 char line[MUL_TLM_LINE];memcpy(line,"UWB3 ",5);const char *hex="0123456789ABCDEF";for(unsigned i=0;i<152;i++){line[5+2*i]=hex[b[i]>>4];line[6+2*i]=hex[b[i]&15];}line[309]=0;
 telemetry_enqueue(telemetry,telemetryEssential,NULL,&head,&tail,&count,&highWater,&dropped,line,false);
 if(active.wifi)telemetry_enqueue(wifiQueue,wifiEssential,wifiQueuedAt,&wifiHead,&wifiTail,&wifiCount,&wifiHigh,&wifiDrops,line,false);
 accepted++;return true;
}
#endif
void uwb_runtime_publish(mulTelemetry_t *r) {
  if(!active.telemetry) return;
  r->sequence=telemetrySequence++;r->epoch=telemetryEpoch;
  r->node=(uint8_t)active.node;r->radio=2;r->mode=(uint8_t)active.mode;r->role=(uint8_t)(active.mode>=4?2:active.role); // Preserve the existing passive UWB3 wire role.
  if(r->type!=mulTlmPeer&&r->type!=mulTlmTdoa&&r->type!=mulTlmVector&&r->type!=mulTlmPlanVector&&r->type!=mulTlmPlanRange&&r->type!=mulTlmPlanRx&&r->type!=mulTlmMultiRx&&r->type!=mulTlmHybridRx&&r->type!=mulTlmClock)r->uptimeMs=HAL_GetTick();
  r->depth=(uint16_t)(count+wifiCount);r->highWater=(uint16_t)(highWater+wifiHigh);
  r->dropped=dropped+wifiDrops;r->uartErrors=esp_link_uart_errors();r->txDropped=esp_link_telemetry_dropped();
  char line[MUL_TLM_LINE];if(!mulTelemetryEncode(line,sizeof(line),r)){dropped++;return;}
  bool important=r->type==mulTlmPlanRange||r->type==mulTlmPlanVector||r->type==mulTlmVector||r->type==mulTlmTdoa||r->type==mulTlmRange||r->type==mulTlmObservation;
  telemetry_enqueue(telemetry,telemetryEssential,NULL,&head,&tail,&count,&highWater,&dropped,line,important);
  if(active.wifi)
    telemetry_enqueue(wifiQueue,wifiEssential,wifiQueuedAt,&wifiHead,&wifiTail,&wifiCount,&wifiHigh,&wifiDrops,line,important);
  accepted++;
}
void uwb_runtime_telemetry(const char *line) {
  mulTelemetry_t r;if(mulTelemetryDecode(line,&r))uwb_runtime_publish(&r);else dropped++;
}
static void telemetry_task(void) {
  if(wifiCount) {
    if((uint32_t)(HAL_GetTick()-wifiQueuedAt[wifiTail])>=1000U) {wifiDrops++;wifiExpired++;wifiTail=(wifiTail+1)%TLM_CAPACITY;wifiCount--;}
    else if(esp_link_telemetry(wifiQueue[wifiTail])) {wifiHandoff++;wifiTail=(wifiTail+1)%TLM_CAPACITY;wifiCount--;}
  }
  if(active.telemetry&&!started&&(uint32_t)(HAL_GetTick()-lastIdleReport)>=active.telemetry_ms) {
    lastIdleReport=HAL_GetTick();mulTelemetry_t r={.type=mulTlmSummary};uwb_runtime_publish(&r);
  }
}
static void reply(const char *s) {usb_console_write(s);}
static void stop(void) {
  if(radioTouched) mul_ads_radio_stop();
  started=false;
}
/* Preflight initialization can fail BEFORE committing any new settings. No main
 * loop radio service/TX occurs here. Stop RX again before all flash operations. */
static bool prepare(const uwb_config_t *c) {
  stop();
  if(!c->mode||!c->rf_enabled) return true;
  uint64_t session;if(!uwb_runtime_session(&session)) return false;
  telemetryEpoch=session;mul_ads_radio_configure(c,session);radioTouched=true;
  int32_t status=mul_ads_radio_init();mul_ads_radio_stop();
  return status==DWT_SUCCESS;
}
static bool resume(const uwb_config_t *c) {
  if(c->mode&&c->rf_enabled && mul_ads_radio_resume()!=DWT_SUCCESS) {stop();return false;}
  active=current=*c;started=c->mode!=0&&c->rf_enabled;applied=true;return true;
}
static void restore(const uwb_config_t *old) {
  if(!prepare(old)||!resume(old)) {
    stop();applied=false;reply("ERR previous radio could not resume; saved settings retained; check hardware then CFG LOAD");
  }
}
static bool update(const uwb_config_t *candidate) {
  const char *error=uwb_config_validate(candidate);
  if(error) {reply("ERR configuration rejected");reply(error);return false;}
  if(applied&&durabilityKnown&&savedValid&&uwb_config_equal(candidate,&active)&&uwb_config_equal(candidate,&saved)) {
    reply("CFG SAVED / ACTIVE (unchanged; no flash write)");return true;
  }
  if(usb_console_write_slots()<8) {
    reply("ERR console busy; let output drain and retry; configuration unchanged");return false;
  }
  uwb_config_t comparable=*candidate;comparable.verbosity=active.verbosity;
  bool loggingOnly=applied&&uwb_config_equal(&comparable,&active);
  if(loggingOnly&&started){
    // A level change never restarts the radio, resets clocks/transport queues,
    // rotates the session or programs flash during a radio deadline.
    current.verbosity=active.verbosity=candidate->verbosity;
    reply(savedValid&&durabilityKnown&&uwb_config_equal(&current,&saved)?
      "CFG SAVED / ACTIVE (unchanged; no flash write)":"CFG ACTIVE verbosity; OFF to persist");
    return true;
  }
  error=epuck_link_flash_error();
  if(error) {reply(error);return false;} /* No active/saved mutation or radio stop. */
  display=0; /* Cancel a paged snapshot before replacing its live radio state. */
  uwb_config_t old=active;
  if(!loggingOnly&&!prepare(candidate)) {reply("ERR radio preflight failed; settings not changed");restore(&old);return false;}
  uint32_t newGeneration;
  if(!uwb_config_save(uwb_runtime_store(),candidate,&newGeneration)) {
    /* A backend may report failure after a complete commit (e.g. verify read
     * failed). Resolve from CRC-validated flash, never from a RAM assumption. */
    uwb_config_t found;uint32_t foundGeneration;
    if(uwb_config_load(uwb_runtime_store(),&found,&foundGeneration)) {
      saved=found;generation=foundGeneration;savedValid=durabilityKnown=true;
      if(uwb_config_equal(&found,candidate)) {newGeneration=foundGeneration;goto committed;}
    } else durabilityKnown=false;
    reply(loggingOnly?"ERR verbosity not saved; previous level retained":"ERR flash update failed; new setting not accepted; restoring previous radio");
    if(!durabilityKnown) reply("ERR storage durability unconfirmed; inspect CFG SHOW/LOAD; no records erased for recovery");
    if(!loggingOnly)restore(&old);
    return false;
  }
committed:
  saved=*candidate;generation=newGeneration;savedValid=durabilityKnown=true;
  /* A post-commit hardware fault is reported honestly: durable but radio off.
   * Retrying LOAD uses the same saved settings without another flash write. */
  current=*candidate;
  if(loggingOnly){active=*candidate;reply("CFG SAVED / ACTIVE");return true;}
  if(!resume(candidate)) {applied=false;reply("ERR configuration SAVED but radio OFF; check hardware, retry CFG LOAD");return false;}
  dropped+=count;head=tail=count=0;wifiDrops+=wifiCount;wifiHead=wifiTail=wifiCount=0;
  esp_link_set_enabled((uint8_t)active.wifi);
  reply("CFG SAVED / ACTIVE");return true;
}
void uwb_runtime_init(void) {
  stop();uwb_config_defaults(&current);active=current;generation=0;applied=false;
  loadedAtBoot=savedValid=uwb_config_load(uwb_runtime_store(),&saved,&generation);
  durabilityKnown=true;
  if(savedValid) current=saved;
  initialized=true;
  if(!uwb_runtime_session(&telemetryEpoch))telemetryEpoch=0;
  if(!prepare(&current)||!resume(&current)) {stop();applied=false;reply("ERR startup radio failed; inspect CFG SHOW, retry CFG LOAD");}
  esp_link_set_enabled((uint8_t)(applied&&current.wifi));
  reply(applied?"STM32/DWM3000 UWB ready; Type HELP or CFG HELP for commands":
    "STM32/DWM3000 console ready; radio OFF (startup error); Type CFG HELP");
}
static const char *identity(uint32_t n) {return n==1?"ALR":n==2?"RLR":"Standalone";}
static const char *onoff(uint32_t n) {return n?"ON":"OFF";}
static const char *configVerbosity(uint32_t n) {return n==0?"Quiet":n==1?"Normal":"Debug";}
static void show(const uwb_config_t *c,const char *label) {
  displayConfig=*c;displayState=label;displayBoot=loadedAtBoot;
  displayGeneration=generation;display=2;displayIndex=0;
}
static void display_output(void) {
  if(!display) return;
  if(display==1) {
    const help_topic_t *topic=&helpTopics[helpPage];
    if(displayIndex>=topic->count) {
      if(helpAll&&helpPage+1<sizeof(helpTopics)/sizeof(*helpTopics)){helpPage++;displayIndex=0;}
      else display=0;
      return;
    }
    /* One bounded line per service call. Keep four queue slots available for
     * errors/safety replies; never wait for CDC or change radio configuration. */
    if(usb_console_write_slots()>4&&usb_console_try_write(topic->lines[displayIndex]))displayIndex++;
    return;
  }
  const uwb_config_t *c=&displayConfig;char text[320];
  if(display==6) {
    const mulRangingPlan_t *p=&c->plan;mulRangingBudget_t b={0};const char *error=mulRangingPlanValidate(p,&b);
    unsigned count=p->policy==MUL_PLAN_TDMA?(unsigned)b.aaPairs+b.ffPairs+b.arPairs:mulRangingPlanCount(p,1);
    if(!c->plan_present) {if(displayIndex){display=0;return;}snprintf(text,sizeof(text),"PLAN absent; use plan init with RF OFF");}
    else if(error){display=0;reply("ERR invalid plan");return;}
    else if(displayIndex==0)snprintf(text,sizeof(text),"PLAN selected=%u codec=%u hash=%08lX generation=%lu RF5=%s",c->plan_selected,mulRangingPlanVersion(p),(unsigned long)mulRangingPlanFingerprint(p),(unsigned long)displayGeneration,(p->enabled&MUL_PLAN_AR)?"scheduled_AR":"passive");
    else if(displayIndex==1)snprintf(text,sizeof(text),"PLAN TIMING slot_ms=%u cycle_ms=%u lead_us=%u process_us=%u air_us=%u guard_us=%u reply_ms=%u aa_start_delay_us=%lu",p->broadcast.slotMs,p->broadcast.periodMs,p->broadcast.txLeadUs,p->broadcast.rxBudgetUs,p->broadcast.airtimeUs,100u*p->broadcast.guard100us,p->replyMs,(unsigned long)p->aaStartDelayUs);
    else if(displayIndex==2&&p->policy==MUL_PLAN_TDMA)snprintf(text,sizeof(text),"TDMA ff=%u kalman_budget_ms=%u twr_window_ms=%u start_us=%lu guard_us=%lu",!!(p->enabled&MUL_PLAN_FF),p->kalmanBudgetMs,p->twrWindowMs,(unsigned long)b.dataEndUs,(unsigned long)b.guardUs);
    else if(displayIndex==2)snprintf(text,sizeof(text),"PLAN RATES aa=%u ar=%u aa_millihz=%u ar_millihz=%u utilization_percent=%u reservation_us=%lu capacity=%u policy=%u aa_priority=%u ar_priority=%u",!!(p->enabled&MUL_PLAN_AA),!!(p->enabled&MUL_PLAN_AR),p->aaMilliHz,p->arMilliHz,p->maxUtilization,(unsigned long)b.reservationUs,b.capacity,p->policy,p->aaPriority,p->arPriority);
    else if(displayIndex<3u+p->broadcast.count)snprintf(text,sizeof(text),"PLAN ALR slot=%u id=%u",displayIndex-3,p->broadcast.ids[displayIndex-3]);
    else if(displayIndex<3u+p->broadcast.count+p->rlrCount){unsigned i=displayIndex-3-p->broadcast.count;snprintf(text,sizeof(text),"PLAN RLR slot=%u id=%u",i,p->rlrs[i]);}
    else {
      unsigned index=displayIndex-3-p->broadcast.count-p->rlrCount;mulRangingOperation_t op;
      if(index>=count||!mulRangingPlanOperation(p,p->policy==MUL_PLAN_TDMA?index:1,p->policy==MUL_PLAN_TDMA?0:index,&op)){display=0;return;}
      snprintf(text,sizeof(text),"PLAN OP cycle=%u index=%u kind=%u initiator=%u responder=%u start_us=%lu poll_us=%lu end_us=%lu",p->policy==MUL_PLAN_TDMA?index:1,p->policy==MUL_PLAN_TDMA?0:index,op.kind,op.initiator,op.responder,(unsigned long)op.startUs,(unsigned long)op.pollUs,(unsigned long)op.endUs);
    }
    if(usb_console_try_write(text))displayIndex++;
    return;
  }
  if(display==5) {
    mulSchedule_t schedule;uwb_config_schedule(c,&schedule);
    if(displayIndex==0)snprintf(text,sizeof(text),"SCHEDULE profile=%u count=%u slot_ms=%u cycle_ms=%u revision=%lu hash=%08lX",schedule.profile,schedule.count,schedule.slotMs,schedule.periodMs,(unsigned long)schedule.revision,(unsigned long)mulScheduleFingerprint(&schedule));
    else if(displayIndex<=schedule.count){unsigned slot=displayIndex-1;snprintf(text,sizeof(text),"ALR slot=%u id=0x%02X offset_ms=%u",slot,schedule.ids[slot],mulScheduleOffsetMs(&schedule,slot));}
    else if(displayIndex==(unsigned)schedule.count+1&&schedule.profile==MUL_PROFILE_EXPERIMENTAL)snprintf(text,sizeof(text),"TIMING experimental=1 tx_lead_us=%u rx_budget_us=%u airtime_us=%u guard_us=%u alr_alr_twr=%u twr_reply_ms=%u",schedule.txLeadUs,schedule.rxBudgetUs,schedule.airtimeUs,100u*schedule.guard100us,mulScheduleAlrRanging(&schedule),mulScheduleReplyMs(&schedule));
    else {display=0;return;}
    if(usb_console_try_write(text))displayIndex++;
    return;
  }
  if(display==4) {
    if(!mul_ads_radio_sync_status(displayIndex,text,sizeof(text))){display=0;return;}
    if(usb_console_try_write(text))displayIndex++;
    return;
  }
  if(display==3) {
    if(displayIndex>=c->peer_count){display=0;return;}
    const uwb_peer_t *p=&c->peers[displayIndex];mulTelemetry_t r={0};
    if(displayStats)mul_ads_radio_peer_stats(displayIndex,&r);
    if(!displayStats) {
      snprintf(text,sizeof(text),"PEER 0x%02X %s interval=%u primary=%u",p->address,p->enabled?"ON":"OFF",p->interval_ms,displayIndex==0);
      if(usb_console_try_write(text))displayIndex++;
      return;
    }
    snprintf(text,sizeof(text),"PEER 0x%02X %s interval=%u attempts=%lu done=%lu abort=%lu timeout=%lu invalid=%lu reject=%lu raw_mm=%ld cal_mm=%ld flags=%u last_ok_ms=%lu",
      p->address,p->enabled?"ON":"OFF",p->interval_ms,(unsigned long)r.attempts,(unsigned long)r.completed,(unsigned long)r.aborted,(unsigned long)r.timeouts,(unsigned long)r.invalid,(unsigned long)r.rejected,(long)r.rawMm,(long)r.calMm,r.flags,(unsigned long)r.uptimeMs);
    if(usb_console_try_write(text))displayIndex++;
    return;
  }
  switch(displayIndex) {
  case 0:snprintf(text,sizeof(text),"Node address:       0x%02lX",(unsigned long)c->node);break;
  case 1:snprintf(text,sizeof(text),"Peer address:       0x%02lX",(unsigned long)c->peer);break;
  case 2:snprintf(text,sizeof(text),"Robot identity:     %s",identity(c->identity));break;
  case 3:snprintf(text,sizeof(text),"UWB mode:           %s",c->mode==5?"HYBRID_STATIC":c->mode==4?"HYBRID":c->mode==1?"TWR":c->mode==2?"BEACON":c->mode==3?"LISTEN":"OFF");break;
  case 4:snprintf(text,sizeof(text),"TWR role:           %s",c->role==1?"Initiator":"Responder");break;
  case 5:snprintf(text,sizeof(text),"Interval:           %lu ms; slot_ms=%lu",(unsigned long)c->interval_ms,(unsigned long)c->slot_ms);break;
  case 6:snprintf(text,sizeof(text),"PHY:                Mixed channel5 / 6.8Mbps / code9 / preamble128");break;
  case 7:snprintf(text,sizeof(text),"TX antenna delay:   %lu DTU",(unsigned long)c->tx_ant_dtu);break;
  case 8:snprintf(text,sizeof(text),"RX antenna delay:   %lu DTU",(unsigned long)c->rx_ant_dtu);break;
  case 9:snprintf(text,sizeof(text),"Calibration:        %s",onoff(c->calibration));break;
  case 10:snprintf(text,sizeof(text),"Correction:         %ld mm",(long)c->correction_mm);break;
  case 11:snprintf(text,sizeof(text),"Diagnostics:        %s",configVerbosity(c->verbosity));break;
  case 12:snprintf(text,sizeof(text),"Telemetry:          %s",onoff(c->telemetry));break;
  case 13:snprintf(text,sizeof(text),"Telemetry interval: %lu ms",(unsigned long)c->telemetry_ms);break;
  case 14:snprintf(text,sizeof(text),"Ranging samples:    %s",onoff(c->samples));break;
  case 15:snprintf(text,sizeof(text),"Schema version:     %u; saved settings loaded at boot: %s",c->plan_present?UWB_CONFIG_PLAN_VERSION:c->schedule.profile==MUL_PROFILE_EXPERIMENTAL?UWB_CONFIG_TIMING_VERSION:c->clock.periodMs?UWB_CONFIG_CLOCK_VERSION:c->schedule.profile?UWB_CONFIG_MULTI_VERSION:UWB_CONFIG_VERSION,displayBoot?"YES":"NO");break;
  case 16:snprintf(text,sizeof(text),"Configuration:      %s",displayState);break;
  case 18:snprintf(text,sizeof(text),"Wi-Fi UART telemetry: %s; format: compact v2",onoff(c->wifi));break;
  case 24:{int32_t um;
    if(mulAntennaOffsetEquivalentUm(UWB_ANTENNA_BASE_TX_DTU,UWB_ANTENNA_BASE_RX_DTU,c->tx_ant_dtu,c->rx_ant_dtu,&um)){
      uint32_t magnitude=um<0?-um:um;
      snprintf(text,sizeof(text),"Antenna baseline=%u/%u offset_mm=MANUAL/CUSTOM (not stored) equivalent_mm=%s%lu.%03lu",UWB_ANTENNA_BASE_TX_DTU,UWB_ANTENNA_BASE_RX_DTU,um<0?"-":"",(unsigned long)(magnitude/1000),(unsigned long)(magnitude%1000));
    }else snprintf(text,sizeof(text),"Antenna baseline=%u/%u offset_mm=MANUAL/CUSTOM equivalent_mm=MANUAL/CUSTOM",UWB_ANTENNA_BASE_TX_DTU,UWB_ANTENNA_BASE_RX_DTU);
    break;
  }
  case 23:snprintf(text,sizeof(text),"Generated plan: present=%u selected=%u; PLAN SHOW for full configuration",c->plan_present,c->plan_selected);break;
  case 22:snprintf(text,sizeof(text),"Protocol role:      %s",c->protocol_role==UWB_PROTOCOL_RLR?"rlr":"standalone");break;
  case 21:snprintf(text,sizeof(text),"RF enabled:         %s; selected mode retained while off",onoff(c->rf_enabled));break;
  case 20:snprintf(text,sizeof(text),"Legacy TDMA roster: reference=0x%02lX follower=0x%02lX",(unsigned long)c->reference,(unsigned long)c->follower);break;
  case 19:snprintf(text,sizeof(text),"Configured peers: %lu (maximum 8)",(unsigned long)c->peer_count);break;
  case 17:snprintf(text,sizeof(text),"Saved generation:   %lu; UWB-only safety policy",(unsigned long)displayGeneration);break;
  default:display=0;return;
  }
  if(usb_console_try_write(text)) displayIndex++;
}
void uwb_runtime_task(void) {
  display_output();telemetry_task();
  if(initialized&&started) mul_ads_radio_process();
  mulReplayService(HAL_GetTick());
  if(initialized&&started&&active.mode>=4)mul_hybrid_radio_log_poll();
}
static bool number(const char *s,unsigned maximum,unsigned *out) {
  if(!s||!*s)return false;
  unsigned base=10,v=0,n=0;
  if(s[0]=='0'&&s[1]=='x'){s+=2;base=16;}
  while(*s){unsigned d=*s>='0'&&*s<='9'?(unsigned)(*s-'0'):*s>='a'&&*s<='f'?(unsigned)(*s-'a'+10):99;
    if(d>=base||d>maximum||v>(maximum-d)/base)return false;
    v=v*base+d;s++;n++;}
  if(!n)return false;
  *out=v;return true;
}
static void plan_command(unsigned nt,char **t) {
 if(nt==2&&!strcmp(t[1],"show")){displayConfig=current;displayGeneration=generation;display=6;displayIndex=0;return;}
 if(current.rf_enabled||started){reply("ERR plan edit requires RF OFF");return;}
 mulRangingPlan_t p;bool selected=current.plan_selected;
 if((nt==2||(nt==3&&!strcmp(t[2],"tdma")))&&!strcmp(t[1],"init")) {
  if(current.plan_present){reply("ERR plan exists; use plan show/set/use");return;}
  memset(&p,0,sizeof(p));uwb_config_schedule(&current,&p.broadcast);p.replyMs=mulScheduleReplyMs(&p.broadcast);
  if(p.broadcast.profile!=MUL_PROFILE_EXPERIMENTAL)mulScheduleExperimental(&p.broadcast);
  p.broadcast.rangingFlags=0;p.aaMilliHz=500;p.arMilliHz=2000;p.maxUtilization=70;
  if(nt==3)mulRangingPlanTdma(&p);
 }else {
  if(!current.plan_present){reply("ERR no plan; use plan init");return;}p=current.plan;
  if(nt==3&&!strcmp(t[1],"mode")&&!strcmp(t[2],"tdma"))mulRangingPlanTdma(&p);
  else if(nt==3&&!strcmp(t[1],"use")) {
   if(!strcmp(t[2],"on"))selected=true;else if(!strcmp(t[2],"off"))selected=false;else {reply("ERR plan use on/off");return;}
  }else if(nt>=2&&(!strcmp(t[1],"alrs")||!strcmp(t[1],"rlrs"))) {
   bool alrs=!strcmp(t[1],"alrs");unsigned n=nt-2;
   if(n>8||(alrs&&n<2)){reply("ERR ALR2..8/RLR0..8 IDs");return;}
   uint8_t *ids=alrs?p.broadcast.ids:p.rlrs;memset(ids,0,8);
   for(unsigned i=0;i<n;i++){unsigned id;if(!number(t[i+2],254,&id)){reply("ERR plan ID: 0..254");return;}ids[i]=(uint8_t)id;}
   if(alrs)p.broadcast.count=(uint8_t)n;else p.rlrCount=(uint8_t)n;
  }else if(nt==4&&!strcmp(t[1],"set")) {
   if(p.policy==MUL_PLAN_TDMA&&(!strcmp(t[2],"aa_millihz")||!strcmp(t[2],"ar_millihz")||
     !strcmp(t[2],"aa_priority")||!strcmp(t[2],"ar_priority")||!strcmp(t[2],"aa_start_delay_us")||!strcmp(t[2],"util_percent"))) {
    reply("ERR TDMA uses kalman_budget_ms/twr_window_ms, not rates");return;
   }
   if(!strcmp(t[2],"aa")||!strcmp(t[2],"ar")||!strcmp(t[2],"ff")) {
    unsigned flag=!strcmp(t[2],"aa")?MUL_PLAN_AA:!strcmp(t[2],"ar")?MUL_PLAN_AR:MUL_PLAN_FF;
    if(!strcmp(t[3],"on"))p.enabled|=flag;else if(!strcmp(t[3],"off"))p.enabled&=~flag;else {reply("ERR plan class on/off");return;}
   }else if(!strcmp(t[2],"policy")) {
    if(!strcmp(t[3],"fair")) {
     if(p.policy==MUL_PLAN_TDMA){p.aaMilliHz=p.arMilliHz=0;p.maxUtilization=70;}
     p.policy=MUL_PLAN_FAIR;p.aaPriority=p.arPriority=0;
    }
    else if(!strcmp(t[3],"freshness"))p.policy=MUL_PLAN_FRESHNESS;
    else {reply("ERR policy fair/freshness");return;}
   }else {
    unsigned n;if(!number(t[3],UINT32_MAX,&n)){reply("ERR plan unsigned integer");return;}
    if(!strcmp(t[2],"revision"))p.broadcast.revision=n;
    else if(!strcmp(t[2],"aa_start_delay_us"))p.aaStartDelayUs=n;
    else {
     if(n>UINT16_MAX){reply("ERR plan field exceeds uint16");return;}
     if(!strcmp(t[2],"kalman_budget_ms")||!strcmp(t[2],"twr_window_ms")) {
      if(p.policy!=MUL_PLAN_TDMA){reply("ERR plan mode tdma first");return;}
      if(!strcmp(t[2],"kalman_budget_ms"))p.kalmanBudgetMs=n;else p.twrWindowMs=n;
     }
     else if(!strcmp(t[2],"aa_millihz"))p.aaMilliHz=n;
     else if(!strcmp(t[2],"ar_millihz"))p.arMilliHz=n;
     else if(!strcmp(t[2],"aa_priority")||!strcmp(t[2],"ar_priority")) {
      if(n>255){reply("ERR priority0..255");return;}
      if(!strcmp(t[2],"aa_priority"))p.aaPriority=n;else p.arPriority=n;
     }
     else if(!strcmp(t[2],"slot_ms"))p.broadcast.slotMs=n;
     else if(!strcmp(t[2],"cycle_ms"))p.broadcast.periodMs=n;
     else if(!strcmp(t[2],"lead_us"))p.broadcast.txLeadUs=n;
     else if(!strcmp(t[2],"process_us"))p.broadcast.rxBudgetUs=n;
     else if(!strcmp(t[2],"air_us"))p.broadcast.airtimeUs=n;
     else if(!strcmp(t[2],"guard_us")){if(n<100||n>10000||n%100){reply("ERR guard_us100..10000 step100");return;}p.broadcast.guard100us=n/100;}
     else if(!strcmp(t[2],"reply_ms")){if(n>255){reply("ERR reply_ms5/10/20");return;}p.replyMs=n;}
     else if(!strcmp(t[2],"util_percent")){if(n>100){reply("ERR utilization10..80");return;}p.maxUtilization=n;}
     else {reply("ERR unknown plan field; CFG HELP");return;}
    }
   }
  }else {reply("ERR plan init/show/use/alrs/rlrs/set");return;}
 }
 uwb_config_t candidate=current;const char *error=uwb_config_plan_set(&candidate,&p,selected);
 if(error)reply(error);else update(&candidate);
}
static void peer_command(unsigned nt,char **t) {
  if(nt==1||(nt==2&&!strcmp(t[1],"help"))) {
    help_start("peers");return;
  }
  if(nt==2&&(!strcmp(t[1],"list")||!strcmp(t[1],"stats"))) {
    displayStats=!strcmp(t[1],"stats");
    if(displayStats&&(!started||active.mode!=1)){reply("ERR peer statistics require active TWR; PEER LIST remains available");return;}
    displayConfig=active;display=3;displayIndex=0;return;
  }
  unsigned id;if((nt!=3&&nt!=4)||!number(t[2],255,&id)){reply("ERR PEER HELP; address 0x00..0xFF");return;}
  uwb_config_t c=current;unsigned i=0;while(i<c.peer_count&&c.peers[i].address!=id)i++;
  if(nt==3&&!strcmp(t[1],"add")) {
    if(i<c.peer_count||id==c.node||c.peer_count==UWB_MAX_PEERS){reply("ERR peer duplicate/self/table full");return;}
    c.peers[c.peer_count++]=(uwb_peer_t){(uint8_t)id,1,(uint16_t)c.interval_ms};
  } else if(i==c.peer_count){reply("ERR peer not configured");return;}
  else if(nt==3&&(!strcmp(t[1],"remove")||!strcmp(t[1],"del"))) {
    if(c.peer_count==1){reply("ERR keep one peer; DISABLE instead");return;}
    if(i==0)c.calibration=0; /* Pair correction never transfers to a new primary. */
    for(unsigned j=i+1;j<c.peer_count;j++)c.peers[j-1]=c.peers[j];
    c.peers[--c.peer_count]=(uwb_peer_t){0};
  } else if(nt==3&&!strcmp(t[1],"enable"))c.peers[i].enabled=1;
  else if(nt==3&&!strcmp(t[1],"disable"))c.peers[i].enabled=0;
  else if(nt==4&&!strcmp(t[1],"interval")) {
    unsigned ms;if(!number(t[3],60000,&ms)||ms<250){reply("ERR interval 250..60000");return;}c.peers[i].interval_ms=(uint16_t)ms;
  } else {reply("ERR PEER HELP");return;}
  c.peer=c.peers[0].address;c.interval_ms=c.peers[0].interval_ms;update(&c);
}
static void rf_command(bool enable) {
  uwb_config_t candidate=current;candidate.rf_enabled=enable;
  if(enable&&!candidate.mode){reply("ERR select a mode before on; no transmitter is inferred");return;}
  /* RF-off is operational even if the flash/safety/output gate refuses a save.
   * Preserve selected mode and every calibration value; never restore TX on a
   * failed off request. Durability is reported separately from runtime state. */
  if(!enable&&(started||active.rf_enabled)){
    stop();active.rf_enabled=current.rf_enabled=0;applied=false;
    /* The update rollback snapshot must also be stopped. A failed flash write
     * must never rearm the old transmitter before returning the off error. */
  }
  if(update(&candidate))reply(enable?"UWB RF ON":"UWB RF OFF; selected mode retained");
  else if(!enable){stop();applied=false;reply("UWB RF OFF; persistence not confirmed; inspect saved settings before reboot");}
}
static const char *mode_name(unsigned mode) {
 static const char *const names[]={"none","twr","beacon","listen","hybrid","hybrid_static"};
 return mode<6?names[mode]:"invalid";
}
bool uwb_runtime_command(const char *line) {
  char copy[64];size_t n=0;while(n<sizeof(copy)&&line[n]) n++;
  if(n>=sizeof(copy)) {reply("ERR oversized command");return true;}
  for(size_t i=0;i<n;i++) {
    if(line[i]<32||line[i]>126) {reply("ERR malformed command");return true;}
    copy[i]=line[i]>='A'&&line[i]<='Z'?line[i]+('a'-'A'):line[i];
  }
  copy[n]=0;char *token[11]={0};unsigned nt=0;char *p=copy;
  while(*p) {
    if(*p==' ') {p++;continue;}
    if(nt==11) {reply("ERR too many command arguments");return true;}
    token[nt++]=p;while(*p&&*p!=' ')p++;
    if(*p)*p++=0;
  }
  if(!nt) return false;
  /* Canonical UWB names are owned here, including syntax errors. They must not
   * fall through into the robot safety dispatcher. Legacy cfg stays available. */
  if(!strcmp(token[0],"plan")){plan_command(nt,token);return true;}
  if(!strcmp(token[0],"status")) {
    if(nt!=1){reply("ERR status takes no arguments");return true;}
    char text[256];snprintf(text,sizeof(text),"UWB STATUS mode=%s addr=0x%02lX protocol_role=%s rf_enabled=%lu running=%u applied=%u durable=%u reference=0x%02lX follower=0x%02lX",
      mode_name(current.mode),(unsigned long)current.node,current.protocol_role==UWB_PROTOCOL_RLR?"rlr":"standalone",(unsigned long)current.rf_enabled,started,applied,durabilityKnown,
      (unsigned long)current.reference,(unsigned long)current.follower);reply(text);return true;
  }
  if(!strcmp(token[0],"on")||!strcmp(token[0],"off")) {
    if(nt!=1){reply("ERR on/off takes no arguments");return true;}
    rf_command(!strcmp(token[0],"on"));
    return true;
  }
  if(!strcmp(token[0],"mode")) {
    if(nt!=2){reply("ERR mode twr/beacon/listen/hybrid/hybrid_static; off controls RF");return true;}
    uwb_config_t candidate=current;
    if(!strcmp(token[1],"off")){rf_command(false);return true;}
    else {
      if(strcmp(token[1],"twr")&&strcmp(token[1],"beacon")&&strcmp(token[1],"listen")&&strcmp(token[1],"hybrid")&&strcmp(token[1],"hybrid_static")){reply("ERR unsupported mode; help config");return true;}
      const char *error=uwb_config_set(&candidate,"mode",token[1]);candidate.protocol_role=candidate.mode>=4?UWB_PROTOCOL_RLR:current.protocol_role;if(error){reply("ERR configuration rejected");reply(error);return true;}
    }
    update(&candidate);return true;
  }
  if(!strcmp(token[0],"role")) {
    if(nt!=2||(strcmp(token[1],"rlr")&&strcmp(token[1],"standalone"))){reply("ERR protocol role: rlr/standalone; ref/follower unavailable; cfg set role selects ADS role");return true;}
    uwb_config_t candidate=current;
    if(!strcmp(token[1],"rlr")) {
      candidate.protocol_role=UWB_PROTOCOL_RLR; // ADS role/identity/calibration are retained.
      if(candidate.mode<4){candidate.mode=4;candidate.rf_enabled=0;}
    } else {
      candidate.protocol_role=UWB_PROTOCOL_STANDALONE;
      if(candidate.mode>=4){candidate.mode=0;candidate.rf_enabled=0;}
    }
    if(update(&candidate))reply(candidate.rf_enabled?"UWB protocol role active":"UWB protocol role selected; RF OFF");
    return true;
  }
  if(!strcmp(token[0],"cal")&&(nt==1||(nt==2&&!strcmp(token[1],"show")))) {
    char text[192];snprintf(text,sizeof(text),"CAL ADS_only=1 enabled=%lu correction_mm=%ld tx_ant_dtu=%lu rx_ant_dtu=%lu passive_tdoa_uses_additive=0 accuracy=UNKNOWN",
      (unsigned long)current.calibration,(long)current.correction_mm,(unsigned long)current.tx_ant_dtu,(unsigned long)current.rx_ant_dtu);reply(text);return true;
  }
  if(!strcmp(token[0],"show")) {
    if(nt>2){reply("ERR show [active|current|saved|defaults]");return true;}
    if(nt==2)token[2]=token[1];
    token[0]="cfg";token[1]="show";nt++;
  } else if(!strcmp(token[0],"save")) {
    if(nt!=1){reply("ERR save takes no arguments");return true;}token[0]="cfg";token[1]="save";nt=2;
  } else if(!strcmp(token[0],"addr")||!strcmp(token[0],"reference")||!strcmp(token[0],"follower")||!strcmp(token[0],"wifi")||!strcmp(token[0],"cal")||
     (!strcmp(token[0],"tlm")&&nt==2&&(!strcmp(token[1],"on")||!strcmp(token[1],"off")))) {
    if(nt!=2){reply("ERR setting command requires one value");return true;}
    char *field=!strcmp(token[0],"addr")?"address":!strcmp(token[0],"cal")?"calibration":!strcmp(token[0],"tlm")?"telemetry":token[0];
    char *value=token[1];token[0]="cfg";token[1]="set";token[2]=field;token[3]=value;nt=4;
  } else if(!strcmp(token[0],"diag")&&nt==1) {
    if(started&&active.mode>=4){token[0]="hybrid";token[1]="diag";}
    else if(started&&active.mode==1){token[0]="peer";token[1]="stats";}
    else {token[0]="tlm";token[1]="status";}nt=2;
  }

  if(nt==2&&!strcmp(token[0],"clock")&&!strcmp(token[1],"show")) {
    char text[384];if(started&&active.mode>=4)mul_hybrid_radio_diagnostics(3,text,sizeof(text));
    else {mulClockFitConfig_t config;uwb_config_clock(&current,&config);snprintf(text,sizeof(text),"CLOCK saved method=%u window=%u compensate=%u period_ms=%u max_delay_ms=%u",config.estimator,config.window,config.compensate,config.periodMs,MUL_PROP_MAX_AGE_MS);}
    reply(text);return true;
  }
  if(nt==2&&!strcmp(token[0],"hybrid")&&(!strcmp(token[1],"status")||!strcmp(token[1],"diag")||!strcmp(token[1],"frames")||!strcmp(token[1],"frequency")||!strcmp(token[1],"ar"))) {
    if(!started||active.mode<4)reply("HYBRID inactive; mode hybrid/hybrid_static requires responder and enabled legacy ALR peers");
    else {
      char text[384];
      if(!strcmp(token[1],"ar")){mul_hybrid_radio_diagnostics(4,text,sizeof(text));reply(text);}
      else if(!strcmp(token[1],"status")){mul_hybrid_radio_status(text,sizeof(text));reply(text);}
      else for(unsigned i=0;i<(!strcmp(token[1],"diag")?6u:3u);i++) {
        if(!strcmp(token[1],"diag"))mul_hybrid_radio_diagnostics(i,text,sizeof(text));
        else if(!strcmp(token[1],"frames"))mul_hybrid_radio_frame(i,text,sizeof(text));
        else if(!mul_hybrid_radio_frequency(i,text,sizeof(text)))break;
        reply(text);
      }
    }return true;
  }
  if(!strcmp(token[0],"hybrid")){reply("ERR hybrid status/diag/frames/frequency/ar");return true;}
  if(nt==2&&!strcmp(token[0],"sync")&&!strcmp(token[1],"status")) {
    if(!started||active.mode!=3)reply("SYNC UNKNOWN; select mode listen for apparent arrival models");
    else {display=4;displayIndex=0;}return true;
  }
  if(!strcmp(token[0],"sync")){reply("ERR sync status");return true;}
  if(!strcmp(token[0],"diag")&&!(nt==2&&!strcmp(token[1],"reset"))){reply("ERR diag [reset]");return true;}
  if(!strcmp(token[0],"peer")){peer_command(nt,token);return true;}
  if(nt==2&&!strcmp(token[0],"diag")&&!strcmp(token[1],"reset")) {
    if(radioTouched&&!mul_ads_radio_reset_stats())reply("ERR transaction active; retry DIAG RESET when idle");
    else {dropped=wifiDrops=accepted=wifiExpired=wifiHandoff=0;highWater=count;wifiHigh=wifiCount;esp_link_reset_diagnostics();reply("DIAG counters reset; safety/session/transaction IDs unchanged");}
    return true;
  }
  if(!strcmp(token[0],"help")) {
    if(nt<=2)help_start(nt==2?token[1]:NULL);
    else reply("ERR help [topic]; use config, hybrid, peers, telemetry, safety or all");
    return true; /* Unknown topics must not fall through to robot safety dispatch. */
  }
  if(!strcmp(token[0],"cfg")&&nt>=3&&!strcmp(token[1],"roster")) {
    if(nt==3&&!strcmp(token[2],"show")){displayConfig=current;display=5;displayIndex=0;return true;}
    if(nt<5||strcmp(token[2],"set")){reply("ERR cfg roster set id0 id1 [id2..id7]");return true;}
    if(current.rf_enabled||started){reply("ERR roster requires RF OFF");return true;}
    uint8_t ids[MUL_MAX_ALRS]={0};
    for(unsigned i=3;i<nt;i++){unsigned id;if(!number(token[i],254,&id)){reply("ERR ALR ID: 0..254");return true;}ids[i-3]=(uint8_t)id;}
    uwb_config_t candidate=current;const char *error=uwb_config_roster(&candidate,ids,nt-3);
    if(error)reply(error);else update(&candidate);return true;
  }
  if(strcmp(token[0],"cfg")&&strcmp(token[0],"tlm")) return false;
  if(!strcmp(token[0],"tlm")) {
    if(nt==2&&!strcmp(token[1],"next")) {
      if(!count) reply("TLM EMPTY");
      else if(usb_console_try_write(telemetry[tail])) {tail=(tail+1)%TLM_CAPACITY;count--;}
    } else if(nt==2&&!strcmp(token[1],"status")) {
      char text[256];snprintf(text,sizeof(text),"TLM STATUS usb=%u wifi=%u capacity_each=4 high=%u/%u drops=%lu/%lu accepted=%lu uart_errors=%lu uart_drops=%lu",
        count,wifiCount,highWater,wifiHigh,(unsigned long)dropped,(unsigned long)wifiDrops,(unsigned long)accepted,(unsigned long)esp_link_uart_errors(),(unsigned long)esp_link_telemetry_dropped());reply(text);
      snprintf(text,sizeof(text),"TLM WIFI ms=%lu admitted_to_uart=%lu expired=%lu queue_lost=%lu oldest_ms=%lu",
        (unsigned long)HAL_GetTick(),(unsigned long)wifiHandoff,(unsigned long)wifiExpired,
        (unsigned long)(wifiDrops-wifiExpired),
        (unsigned long)(wifiCount?HAL_GetTick()-wifiQueuedAt[wifiTail]:0U));reply(text);
    } else reply("ERR TLM NEXT | STATUS");
    return true;
  }
  if(nt==1||(nt==2&&!strcmp(token[1],"help"))) {help_start("config");}
  else if((nt==2||nt==3)&&!strcmp(token[1],"show")) {
    if(nt==3&&!strcmp(token[2],"defaults")) {uwb_config_t factory;uwb_config_defaults(&factory);show(&factory,"FACTORY DEFAULTS (not changed)");}
    else if(nt==3&&!strcmp(token[2],"saved")) {
      if(savedValid) show(&saved,durabilityKnown?"SAVED (last verified record)":"LAST VERIFIED SNAPSHOT; storage now UNCONFIRMED");
      else reply("CFG no valid saved configuration; factory defaults are separate");
    } else if(nt==2||!strcmp(token[2],"current")||!strcmp(token[2],"active"))
      show(nt==3&&!strcmp(token[2],"active")?&active:&current,!durabilityKnown?"DURABILITY UNCONFIRMED":!applied?"RADIO OFF / runtime differs from requested settings":savedValid&&uwb_config_equal(&active,&saved)?"SAVED / ACTIVE":savedValid?"ACTIVE verbosity; OFF to persist":"FACTORY DEFAULTS / ACTIVE (not saved)");
    else reply("ERR SHOW accepts ACTIVE, SAVED, DEFAULTS");
  } else if(nt==4&&!strcmp(token[1],"set")) {
    if((!strcmp(token[2],"antenna_offset_mm")||!strncmp(token[2],"clock_",6)||!strcmp(token[2],"reference")||!strcmp(token[2],"follower")||!strcmp(token[2],"slot_ms")||!strcmp(token[2],"cycle_ms")||!strcmp(token[2],"tx_lead_us")||!strcmp(token[2],"rx_budget_us")||!strcmp(token[2],"airtime_us")||!strcmp(token[2],"guard_us")||!strcmp(token[2],"alr_alr_twr")||!strcmp(token[2],"twr_reply_ms")||!strcmp(token[2],"schedule_revision")||!strcmp(token[2],"profile"))&&(current.rf_enabled||started)){reply("ERR schedule change requires RF OFF");return true;}
    uwb_config_t candidate=current;uint32_t oldTx=current.tx_ant_dtu,oldRx=current.rx_ant_dtu;const char *error=uwb_config_set(&candidate,token[2],token[3]);
    /* Preserve legacy cfg set mode auto-start semantics. Canonical mode above
     * changes only selection; explicit on/off is independent. */
    if(!error&&!strcmp(token[2],"mode"))candidate.rf_enabled=candidate.mode!=0;
    if(error) {reply("ERR configuration rejected");reply(error);}
    else if(update(&candidate) && (candidate.tx_ant_dtu!=oldTx||candidate.rx_ant_dtu!=oldRx))
      reply("CFG antenna delay changed; calibration disabled; refit before enabling");
  } else if(nt==2&&!strcmp(token[1],"defaults")) {uwb_config_t factory;uwb_config_defaults(&factory);update(&factory);}
  else if(nt==2&&(!strcmp(token[1],"load")||!strcmp(token[1],"revert"))) {
    uwb_config_t loaded;uint32_t gen;
    if(uwb_config_load(uwb_runtime_store(),&loaded,&gen)) update(&loaded);
    else {durabilityKnown=false;reply("ERR no readable valid saved record; active configuration unchanged; flash not modified");}
  } else if(nt==2&&(!strcmp(token[1],"apply")||!strcmp(token[1],"save"))) update(&current);
  else reply("ERR malformed CFG command; use CFG HELP");
  return true;
}
#endif
