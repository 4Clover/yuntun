#pragma once
#include <cmath>
#include <cstdint>

// Cached pigment/detail only. Moving anisotropic reflections belong to the
// renderer, so this texture does not bake a white spotlight into the record.
inline uint32_t VinylBaseColor(float radius,float half){
    auto saturate=[](float value){return std::fmax(0.f,std::fmin(1.f,value));};
    auto smooth=[&](float value){float t=saturate(value);return t*t*(3.f-2.f*t);};
    auto line=[&](float center,float width){return smooth(1.f-std::abs(radius-center)/width);};
    half=std::fmax(1.f,half);
    const float pixel=1.f/half;

    // Keep the same physical groove positions at every size; fade unresolved
    // grooves instead of turning a small record into a moire target.
    const float visibility=smooth((6.28318530718f*half/880.f-.85f)/1.25f);
    const float phase=radius*880.f+.45f*std::sin(radius*71.f)+.18f*std::sin(radius*163.f);
    const float groove=std::cos(phase);
    const float fine=std::cos(phase*2.f+.35f);
    const float recorded=smooth((radius-.312f)/.015f)*smooth((.804f-radius)/.012f);

    // Slightly different recording bands, separated by narrow, quieter land.
    // Low contrast and unequal spacing avoid decorative concentric bullseyes.
    float land=0.f;
    constexpr float seams[]={.386f,.514f,.653f,.746f};
    for(float seam:seams)
        land=std::fmax(land,line(seam,std::fmax(.0025f,pixel*.75f)));
    const float band=.75f*std::sin(radius*29.f)+.40f*std::sin(radius*53.f+.7f);
    float ink=16.5f+recorded*(band+(1.f-land)*visibility*(2.6f*groove+.55f*fine)-1.1f*land);

    // The inner run-out is smoother, with wider, faintly engraved turns.
    const float runout=smooth((radius-.250f)/.010f)*smooth((.313f-radius)/.012f);
    ink+=runout*(.8f+1.3f*std::cos(radius*260.f));
    ink-=1.8f*line(.246f,std::fmax(.002f,pixel*.65f));

    // Pressed outer lip: a dark trough and a restrained bevel, never a silver ring.
    ink-=2.2f*line(.809f,std::fmax(.004f,pixel));
    ink+=5.f*line(.826f,std::fmax(.005f,pixel*1.1f));
    ink-=4.f*smooth((radius-.831f)/.004f);

    const auto channel=[](float value){return uint32_t(std::fmax(0.f,std::fmin(255.f,value))+.5f);};
    return 0xff000000u|(channel(ink)<<16)|(channel(ink+.45f)<<8)|channel(ink+.9f);
}
