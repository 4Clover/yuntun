#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Small, procedural changer assembly. All primitives use the card's projection
// and retain its existing alpha exactly; they cannot enlarge its desktop shape.
namespace ChangerHardwareDetail {
inline float Unit(float value){return std::isfinite(value)?std::clamp(value,0.f,1.f):0.f;}
struct Ink {float r,g,b;};
struct Painter {
    Surface& frame;const CardProjection& projection;float opacity;
    uint32_t* pixels;
    Painter(Surface& target,const CardProjection& view,float alpha)
        :frame(target),projection(view),opacity(alpha),pixels(static_cast<uint32_t*>(target.bits)){}
    void Blend(int x,int y,Ink ink,float coverage){
        auto& old=pixels[y*frame.w+x];
        // Leave transparent/antialiased silhouette pixels completely untouched.
        if((old>>24)!=255)return;
        unsigned alpha=unsigned(Unit(coverage*opacity)*255.f+.5f);
        if(!alpha)return;
        unsigned keep=255-alpha;
        auto channel=[&](unsigned under,float over){return (under*keep+unsigned(std::clamp(over,0.f,255.f))*alpha+127)/255;};
        old=0xff000000u|(channel((old>>16)&255,ink.r)<<16)|(channel((old>>8)&255,ink.g)<<8)|channel(old&255,ink.b);
    }
    template<class F> void Region(float x0,float y0,float x1,float y1,F paint){
        const int left=std::max(0,int(std::floor(x0))),right=std::min(frame.w-1,int(std::ceil(x1)));
        const int top=std::max(0,int(std::floor(y0))),bottom=std::min(frame.h-1,int(std::ceil(y1)));
        for(int y=top;y<=bottom;++y)for(int x=left;x<=right;++x)paint(x,y);
    }
    // Project a small round rod, then shade its cylindrical cross-section.
    // Restrict work to its own screen rectangle, rather than scanning the card.
    void Rod(CardVector first,CardVector last,float radius,Ink color,bool metal=true,float alpha=1.f,float blur=0.f){
        auto a=projection.Project(first.x,first.y,first.z),b=projection.Project(last.x,last.y,last.z);
        float dx=b.x-a.x,dy=b.y-a.y,length2=dx*dx+dy*dy,length=std::sqrt(length2);
        if(length<.001f)return;
        float wx=last.x-first.x,wy=last.y-first.y,worldLength=std::hypot(wx,wy);
        float sideX=worldLength>.0001f?-wy/worldLength:1.f,sideY=worldLength>.0001f?wx/worldLength:0.f;
        auto middle=(first+last)*.5f;
        auto m=projection.Project(middle.x,middle.y,middle.z);
        auto side=projection.Project(middle.x+sideX*radius,middle.y+sideY*radius,middle.z);
        auto up=projection.Project(middle.x,middle.y,middle.z+radius);
        float normalX=-dy/length,normalY=dx/length;
        float sideWidth=(side.x-m.x)*normalX+(side.y-m.y)*normalY;
        float upWidth=(up.x-m.x)*normalX+(up.y-m.y)*normalY;
        float width=std::max(.35f,std::hypot(sideWidth,upWidth));
        float feather=std::max(.8f,blur*projection.half*projection.fit),reach=width+feather;
        Region(std::min(a.x,b.x)-reach,std::min(a.y,b.y)-reach,std::max(a.x,b.x)+reach,std::max(a.y,b.y)+reach,[&](int x,int y){
            float px=x-a.x,py=y-a.y,t=std::clamp((px*dx+py*dy)/length2,0.f,1.f);
            float ex=px-dx*t,ey=py-dy*t,distance2=ex*ex+ey*ey;
            if(distance2>reach*reach)return;
            float coverage=Unit((width+feather*.5f-std::sqrt(distance2))/feather)*alpha;
            if(coverage<=0)return;
            Ink ink=color;
            if(metal){
                float across=std::clamp((px*normalX+py*normalY)/width,-1.f,1.f);
                float roundness=std::sqrt(std::max(0.f,1.f-across*across));
                float glint=Unit(1.f-std::abs(across+.35f)/.24f);
                float level=.34f+.60f*roundness+.22f*glint*glint;
                ink={color.r*level,color.g*level,color.b*level};
            }
            Blend(x,y,ink,coverage);
        });
    }
    // Affine projected ellipse is sufficient for these tiny bearings and caps.
    void Disc(CardVector position,float radius,Ink color,bool ring=false,float alpha=1.f){
        auto center=projection.Project(position.x,position.y,position.z);
        auto a=projection.Project(position.x+radius,position.y,position.z);
        auto b=projection.Project(position.x,position.y+radius,position.z);
        float ax=a.x-center.x,ay=a.y-center.y,bx=b.x-center.x,by=b.y-center.y;
        float determinant=ax*by-ay*bx;
        if(std::abs(determinant)<.01f)return;
        float extentX=std::hypot(ax,bx),extentY=std::hypot(ay,by);
        float pixelsPerUnit=std::max(.5f,std::min(std::hypot(ax,ay),std::hypot(bx,by)));
        Region(center.x-extentX-1,center.y-extentY-1,center.x+extentX+1,center.y+extentY+1,[&](int x,int y){
            float px=x-center.x,py=y-center.y;
            float u=(px*by-py*bx)/determinant,v=(py*ax-px*ay)/determinant;
            float r=std::hypot(u,v),coverage=Unit((1.f-r)*pixelsPerUnit+.5f)*alpha;
            if(coverage<=0)return;
            float light=std::clamp(.89f-.20f*u-.25f*v,.44f,1.18f);
            if(ring&&r<.70f)light*=.34f;
            else if(r>.86f)light*=.65f;
            Blend(x,y,{color.r*light,color.g*light,color.b*light},coverage);
        });
    }
    void Plate(const std::array<CardVector,4>& vertices,Ink color){
        std::array<CardProjection::Point,4> points;
        float x0=float(frame.w),y0=float(frame.h),x1=0,y1=0,area=0;
        for(size_t i=0;i<4;++i){
            points[i]=projection.Project(vertices[i].x,vertices[i].y,vertices[i].z);
            x0=std::min(x0,points[i].x);y0=std::min(y0,points[i].y);
            x1=std::max(x1,points[i].x);y1=std::max(y1,points[i].y);
        }
        float dx[4],dy[4],length[4];
        for(int i=0;i<4;++i){auto a=points[i],b=points[(i+1)%4];area+=a.x*b.y-b.x*a.y;dx[i]=b.x-a.x;dy[i]=b.y-a.y;length[i]=std::hypot(dx[i],dy[i]);if(length[i]<.001f)return;}
        if(std::abs(area)<.01f)return;
        float winding=area>0?1.f:-1.f;
        Region(x0-1,y0-1,x1+1,y1+1,[&](int x,int y){
            float distance=1000;
            for(int i=0;i<4;++i)distance=std::min(distance,winding*(dx[i]*(y-points[i].y)-dy[i]*(x-points[i].x))/length[i]);
            float coverage=Unit(distance+.5f);if(coverage<=0)return;
            float across=Unit(((x-points[0].x)*dx[0]+(y-points[0].y)*dy[0])/(length[0]*length[0]));
            float stripe=Unit(1.f-std::abs(across-.28f)/.22f);
            float light=.75f+.27f*stripe;
            Blend(x,y,{color.r*light,color.g*light,color.b*light},coverage);
        });
    }
};
} // namespace ChangerHardwareDetail

// swing: 0 at the right lead-in groove, 1 safely outside the record.
// lift: 0 stylus down, 1 raised; opacity: 0 completely hidden.
// spindleLift: 0 normal spindle, 1 extended for the raised changer record.
inline void RenderChangerHardware(Surface& frame,const CardProjection& projection,
    float swing,float lift,float opacity,float spindleLift){
    using namespace ChangerHardwareDetail;
    opacity=Unit(opacity);
    if(opacity<=0||!projection.back||projection.eye.z<=projection.faceHeight+.001f)return;
    swing=Unit(swing);lift=Unit(lift);spindleLift=Unit(spindleLift);
    Painter draw(frame,projection,opacity);
    constexpr float pivotX=.79f,pivotY=-.72f;
    const float turn=-.17f*swing,cosine=std::cos(turn),sine=std::sin(turn);
    auto arm=[&](float x,float y,float z){
        const float dx=x-pivotX,dy=y-pivotY;
        return CardVector{pivotX+dx*cosine-dy*sine,pivotY+dx*sine+dy*cosine,
            z+.045f*lift*std::min(1.f,std::hypot(dx,dy)/1.13f)};
    };
    const std::array<CardVector,4> tube={arm(.79f,-.70f,.073f),arm(.78f,-.20f,.064f),
        arm(.728f,.215f,.050f),arm(.704f,.285f,.043f)};
    const Ink silver{213,218,222},darkMetal{82,88,95},shadow{4,7,10};
    auto shadePoint=[](CardVector p){return CardVector{p.x+.025f+p.z*.24f,p.y+.025f+p.z*.26f,.003f};};
    // A separated soft contact shadow makes the lift readable even head-on.
    for(size_t i=1;i<tube.size();++i)draw.Rod(shadePoint(tube[i-1]),shadePoint(tube[i]),.015f,shadow,false,.22f,.015f+.012f*lift);
    draw.Rod(shadePoint(arm(.702f,.277f,.04f)),shadePoint(arm(.691f,.345f,.035f)),.032f,shadow,false,.20f,.018f);
    draw.Disc({pivotX+.012f,pivotY+.014f,.002f},.071f,shadow,false,.28f);

    // Fixed mounting cup, gimbal and short rear counterweight.
    draw.Disc({pivotX,pivotY,.009f},.067f,{48,53,59});
    draw.Disc({pivotX,pivotY,.026f},.057f,{184,192,198},true);
    draw.Rod({pivotX,pivotY,.025f},{pivotX,pivotY-.006f,.081f},.026f,darkMetal);
    draw.Rod(arm(.796f,-.76f,.074f),arm(.807f,-.847f,.075f),.035f,silver);
    draw.Rod(arm(.799f,-.77f,.074f),arm(.801f,-.785f,.074f),.036f,{107,114,121});
    draw.Disc({pivotX,pivotY,.080f},.041f,{189,197,203},true);
    draw.Rod({pivotX-.043f,pivotY,.075f},{pivotX+.043f,pivotY,.075f},.012f,silver);
    draw.Disc({pivotX,pivotY,.086f},.011f,{64,71,77});
    for(size_t i=1;i<tube.size();++i)draw.Rod(tube[i-1],tube[i],.012f,silver);

    // Black cartridge below a brushed, tapered headshell with three plain slots.
    draw.Rod(arm(.696f,.308f,.020f),arm(.688f,.354f,.018f),.021f,{30,33,37},false);
    draw.Plate({arm(.682f,.268f,.047f),arm(.737f,.281f,.047f),
        arm(.717f,.352f,.041f),arm(.662f,.341f,.041f)},silver);
    draw.Rod(arm(.682f,.268f,.049f),arm(.662f,.341f,.043f),.0032f,{239,242,244});
    draw.Rod(arm(.662f,.341f,.038f),arm(.717f,.352f,.038f),.004f,darkMetal);
    for(int slot=0;slot<3;++slot){
        float x=.689f+slot*.013f;
        draw.Rod(arm(x,.287f+slot*.003f,.049f),arm(x-.009f,.319f+slot*.003f,.046f),.0028f,{67,73,79},false,.85f);
    }
    // Small finger lift and a short visible cantilever; no lettering or marks.
    draw.Rod(arm(.730f,.305f,.047f),arm(.754f,.314f,.062f),.0045f,silver);
    draw.Rod(arm(.754f,.314f,.062f),arm(.757f,.294f,.070f),.0045f,silver);
    draw.Rod(arm(.688f,.349f,.018f),arm(.690f,.361f,.012f),.0035f,{191,181,151});

    // Compact stepped changer spindle. The slight dogleg remains visible when
    // looking straight down, while the shaft height follows the lifted disc.
    const float height=.075f+.21f*spindleLift;
    draw.Disc({.008f,.012f,.011f},.037f,shadow,false,.32f);
    draw.Disc({0,0,CardProjection::recordHeight+.001f},.031f,{168,177,184},true);
    draw.Rod({0,0,.014f},{-.010f,-.022f,height},.0085f,silver);
    draw.Rod({-.010f,-.022f,height},{-.025f,-.034f,height+.010f},.008f,{229,234,237});
    draw.Disc({-.025f,-.034f,height+.012f},.010f,{220,227,231});
    draw.Rod({-.020f,-.010f,height*.56f},{.011f,-.004f,height*.56f},.0038f,darkMetal);
}
