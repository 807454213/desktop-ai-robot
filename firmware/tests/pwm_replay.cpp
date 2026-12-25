// QEMU-only replay. No call to safe_boot, init_actuators, GPIO or a real LEDC device.
// Include the actual ISR in this test translation unit, redirecting only its MMIO target.
#include "hal/ledc_ll.h"
#include "esp_rom_sys.h"
static ledc_dev_t virtual_ledc;
#define LEDC virtual_ledc
#include "board/io.cpp"
#undef LEDC
using namespace device;
namespace {
static Playback pcm;
static const unsigned char clip[]={
#include "clip.inc"
};
constexpr unsigned packet_size=pcm_length+4;
static_assert(sizeof(clip)%packet_size==0);
constexpr unsigned total=sizeof(clip)/packet_size;
#define VERIFY(b) do { if(!(b)){esp_rom_printf("PWM_REPLAY_FAIL line=%d\n",__LINE__);return;} }while(0)
}
extern "C" void app_main() {
    esp_rom_install_uart_printf();
    esp_rom_printf("SHADOW_START\n");
    static_assert(total>4 && total<=play_limit);
    auto& out=virtual_ledc.channel_group[LEDC_LOW_SPEED_MODE].channel[LEDC_CHANNEL_4];
    pcm.outputs_applied(false,false,0);
    unsigned sent=0,used=0,n=0,nonzero=0;
    uint32_t checksum=2166136261u;
    unsigned vmin=255,vmax=0;
    Ms now=0;
    for (unsigned round=0;round<total+30;++round) {
        while(sent<total && sent-used<play_window) {
            VERIFY(pcm.receive({clip+sent*packet_size,packet_size},now,true));
            ++sent;
        }
        pcm.tick(now);
        pcm.outputs_applied(pcm.busy(now),pcm.amp(),now);
        std::array<uint8_t,4> notice{};
        if(pcm.report(notice)) {
            VERIFY(u16(notice.data())==u16(clip));
            const auto status=u16(notice.data()+2);
            if(status==play_done) {
                VERIFY(!pcm.amp() && !pcm.busy(now) && n==total*Playback::samples && nonzero>1000);
                esp_rom_printf("PWM_REPLAY_PASS blocks=%u samples=%u active=%u min=%u max=%u checksum=%08x\n",total,n,nonzero,vmin,vmax,checksum);
                return;
            }
            VERIFY(status!=play_failed && status<=sent && status>used);
            used=status;
        }
        for(unsigned i=0;i<Playback::samples;++i) {
            out.conf0.low_speed_update=0;
            out.conf1.duty_start=0;
            out.duty.duty=0;
            VERIFY(!device::board::audio_sample(nullptr,nullptr,&pcm));
            VERIFY(out.conf0.low_speed_update==1 && out.conf1.duty_start==1);
            const auto raw=out.duty.duty;
            if(!pcm.running()) { VERIFY(raw==(128u<<4)); continue; }
            VERIFY(pcm.amp() && n<total*Playback::samples);
            const auto code=raw>>4;
            const auto off=(n/Playback::samples)*packet_size+4+(n%Playback::samples)*2;
            int sample=int16_t(u16(clip+off));
            const auto expected=128+sample*114/32768;
            VERIFY(raw==(unsigned(expected)<<4));
            if(code!=128) ++nonzero;
            ++n;
            if(code<vmin)vmin=code;
            if(code>vmax)vmax=code;
            checksum=(checksum^code)*16777619u;
        }
        now+=20; // deterministic calls, no real-time or physical PWM claim
    }
    esp_rom_printf("PWM_REPLAY_FAIL timeout\n");
}
