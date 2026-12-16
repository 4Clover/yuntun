#pragma once
#include "CardProjection.h"
struct RecordPlacement {
    float height=0,angle=0,opacity=1;
    const Surface* under=nullptr;
};
// Bounded, on-demand software projection. No graphics device or idle render loop.
struct HoverMotion {
    float x=0,y=0,light=0,targetX=0,targetY=0,targetLight=0;
    void Target(float px,float py,bool inside){targetX=inside?px:0;targetY=inside?py:0;targetLight=inside?1.f:0.f;}
    bool Pending() const{return std::abs(x-targetX)>.0005f||std::abs(y-targetY)>.0005f||std::abs(light-targetLight)>.0005f;}
    bool Step(float milliseconds){
        float k=1.f-std::exp(-std::min(80.f,milliseconds)/55.f);
        x+=(targetX-x)*k;y+=(targetY-y)*k;light+=(targetLight-light)*k;
        if(!Pending()){x=targetX;y=targetY;light=targetLight;return false;}return true;
    }
    void Reset(){x=y=light=targetX=targetY=targetLight=0;}
};
void RenderCardEdge(const Surface& source,Surface& destination,const CardProjection& p,float radius,const Surface* other=nullptr){
    using Point=CardProjection::Point;
    std::vector<Point> border;float rounding=std::min(.25f,radius/p.half);
    if(rounding>0){
        constexpr float pi=3.14159265359f;
        for(int corner=0;corner<4;++corner)for(int step=0;step<=6;++step){
            float angle=(-.5f+corner*.5f+step/12.f)*pi;
            float cx=corner<2?1-rounding:-1+rounding,cy=corner==0||corner==3?-1+rounding:1-rounding;
            border.push_back({cx+rounding*std::cos(angle),cy+rounding*std::sin(angle)});
        }
    }else border={{1,-1},{1,1},{-1,1},{-1,-1}};
    // Sample each local part of the rim, rather than applying one average color to every edge.
    std::vector<Point> detailed;detailed.reserve(128);
    for(size_t i=0;i<border.size();++i){
        auto u=border[i],v=border[(i+1)%border.size()];int steps=std::max(1,int(std::ceil(std::hypot(v.x-u.x,v.y-u.y)/.10f)));
        for(int step=0;step<steps;++step){float t=float(step)/steps;detailed.push_back({u.x+(v.x-u.x)*t,u.y+(v.y-u.y)*t});}
    }
    border=std::move(detailed);
    struct Tint {float r,g,b;};
    auto sampleTint=[](const Surface& face,Point point){
        const auto texture=static_cast<const uint32_t*>(face.bits);
        int px=int((point.x*.5f+.5f)*(face.w-1)),py=int((point.y*.5f+.5f)*(face.h-1));
        int stride=std::max(1,face.w/80);unsigned red=0,green=0,blue=0;
        for(int y=-2;y<=2;++y)for(int x=-2;x<=2;++x){
            auto sample=texture[Clamp(py+y*stride,0,face.h-1)*face.w+Clamp(px+x*stride,0,face.w-1)];
            red+=(sample>>16)&255;green+=(sample>>8)&255;blue+=sample&255;
        }
        float gray=(red+green+blue)/75.f;
        return Tint{red/25.f*.58f+gray*.12f+48,green/25.f*.58f+gray*.12f+49,blue/25.f*.58f+gray*.12f+51};
    };
    auto blurredTint=[&](Point point){
        const auto current=sampleTint(source,point);
        if(!other||p.rimMix<=0.f)return current;
        const auto opposite=sampleTint(*other,p.OtherSide(point));
        return Tint{current.r+(opposite.r-current.r)*p.rimMix,
                    current.g+(opposite.g-current.g)*p.rimMix,
                    current.b+(opposite.b-current.b)*p.rimMix};
    };
    auto pixels=static_cast<uint32_t*>(destination.bits);int size=destination.w;
    for(size_t index=0;index<border.size();++index){
        Point u=border[index],v=border[(index+1)%border.size()];
        const float dxSide=v.x-u.x,dySide=v.y-u.y;
        const float facing=other
            ?dySide*(p.eye.x-u.x)-dxSide*(p.eye.y-u.y)
            :dySide*p.view.right.z-dxSide*p.view.down.z;
        if(facing<=0)continue;
        Tint first=blurredTint(u),last=blurredTint(v);
        Point corners[]={p.Project(u.x,u.y),p.Project(v.x,v.y),p.Project(v.x,v.y,-p.thickness),p.Project(u.x,u.y,-p.thickness)};
        float minX=float(size),minY=float(size),maxX=0,maxY=0,area=0;
        float dx[4],dy[4],length[4];bool degenerate=false;
        for(int i=0;i<4;++i){auto q=corners[i],next=corners[(i+1)%4];minX=std::min(minX,q.x);maxX=std::max(maxX,q.x);minY=std::min(minY,q.y);maxY=std::max(maxY,q.y);area+=q.x*next.y-q.y*next.x;dx[i]=next.x-q.x;dy[i]=next.y-q.y;length[i]=std::hypot(dx[i],dy[i]);degenerate|=length[i]<.0001f;}
        if(degenerate||std::abs(area)<.0001f)continue;
        float orientation=area>0?1.f:-1.f;
        for(int y=Clamp(int(std::floor(minY)),0,size-1);y<=Clamp(int(std::ceil(maxY)),0,size-1);++y)
        for(int x=Clamp(int(std::floor(minX)),0,size-1);x<=Clamp(int(std::ceil(maxX)),0,size-1);++x){
            float distance=100;
            for(int i=0;i<4;++i)distance=std::min(distance,orientation*(dx[i]*(y-corners[i].y)-dy[i]*(x-corners[i].x))/length[i]);
            float coverage=std::max(0.f,std::min(1.f,distance+.5f));if(coverage<=0)continue;
            unsigned alpha=unsigned(coverage*225);if(!alpha)continue;
            auto old=pixels[y*size+x];unsigned oldAlpha=old>>24,total=alpha+oldAlpha,combined=std::min(225u,total);
            float polish=.94f+.06f*std::max(0.f,1-distance);
            float along=std::max(0.f,std::min(1.f,((x-corners[0].x)*dx[0]+(y-corners[0].y)*dy[0])/(length[0]*length[0])));
            float tintR=first.r+(last.r-first.r)*along,tintG=first.g+(last.g-first.g)*along,tintB=first.b+(last.b-first.b)*along;
            unsigned r=unsigned(std::min(255.f,tintR*polish)),g=unsigned(std::min(255.f,tintG*polish)),b=unsigned(std::min(255.f,tintB*polish));
            // Adjacent softened segments share coverage; combining it avoids dark seams along the rim.
            r=(r*alpha+((old>>16)&255)*255)*combined/(total*255);
            g=(g*alpha+((old>>8)&255)*255)*combined/(total*255);
            b=(b*alpha+(old&255)*255)*combined/(total*255);
            pixels[y*size+x]=(combined<<24)|(r<<16)|(g<<8)|b;
        }
    }
}
inline uint32_t CardBilinear(const uint32_t* pixels,int size,float x,float y){
    x=std::max(0.f,std::min(float(size-1),x));y=std::max(0.f,std::min(float(size-1),y));
    int ix=int(x),iy=int(y),jx=std::min(ix+1,size-1),jy=std::min(iy+1,size-1);
    unsigned ax=unsigned((x-ix)*256),ay=unsigned((y-iy)*256);
    auto mix=[](uint32_t a,uint32_t b,unsigned t){
        return ((((a&0xff00ff)*(256-t)+(b&0xff00ff)*t)>>8)&0xff00ff)|
               ((((a&0x00ff00)*(256-t)+(b&0x00ff00)*t)>>8)&0x00ff00);
    };
    return mix(mix(pixels[iy*size+ix],pixels[iy*size+jx],ax),mix(pixels[jy*size+ix],pixels[jy*size+jx],ax),ay);
}
inline float CardCoverage(float x,float y,int size,float radius){
    float center=(size-1)*.5f;
    float qx=std::abs(x-center)-(size*.5f-radius),qy=std::abs(y-center)-(size*.5f-radius);
    float distance;
    if(qx>0&&qy>0)distance=std::sqrt(qx*qx+qy*qy)-radius;
    else distance=std::max(qx,qy)-radius;
    return std::max(0.f,std::min(1.f,.5f-distance));
}
__forceinline uint32_t RecordDropLight(uint32_t rgb,float x,float y,float light,
    float lightX,float lightY,float bandCenter){
    const float radial=x*x+y*y;
    if(radial>.235f*.235f){
        float along=x*lightX+y*lightY;
        float sun=std::min(1.f,along*along/(radial+.00001f));
        float wing=sun*sun;wing*=wing;
        float core=wing*wing;core*=core;core*=core;
        float ink=float((rgb&255)+((rgb>>8)&255)+((rgb>>16)&255))/3.f;
        float groove=std::max(.35f,std::min(1.35f,(ink-8.f)*.085f));
        float reflection=(.035f*wing+.22f*core)*(along>0?1.f:.67f)*groove;
        if(ink>80)reflection*=.10f;
        float strength=reflection*(.82f+.18f*light);
        const unsigned r=std::min(255u,((rgb>>16)&255)+unsigned(strength*225));
        const unsigned g=std::min(255u,((rgb>>8)&255)+unsigned(strength*236));
        const unsigned b=std::min(255u,(rgb&255)+unsigned(strength*248));
        return (r<<16)|(g<<8)|b;
    }
    float band=std::max(0.f,1-std::abs(x*.78f+y*.42f-bandCenter)/.95f);
    band*=band;band*=band;
    const unsigned highlight=unsigned(light*(.012f+.26f*band)*.035f*256);
    unsigned b=rgb&255,g=(rgb>>8)&255,r=(rgb>>16)&255;
    b+=((255-b)*highlight)>>8;g+=((255-g)*highlight)>>8;r+=((255-r)*highlight)>>8;
    return (r<<16)|(g<<8)|b;
}
// Two coaxial finite cylinders share the sleeve's camera and aperture. During
// the short transparent release only, both colors are sampled along the same
// ray; the opaque part of the fall samples the nearest visible record alone.
void RenderRecordDrop(const Surface& source,Surface& destination,const HoverMotion& motion,float radius,
    const CardProjection& projection,const Surface& frosted,const Surface* other,const RecordPlacement& record){
    const int size=source.w;
    const auto incoming=static_cast<const uint32_t*>(source.bits);
    const auto previous=record.under?static_cast<const uint32_t*>(record.under->bits):nullptr;
    const auto plate=static_cast<const uint32_t*>(frosted.bits);
    auto output=static_cast<uint32_t*>(destination.bits);
    memset(output,0,size_t(size)*size*4);
    RenderCardEdge(frosted,destination,projection,radius,other);
    const auto eye=projection.eye;
    const float faceHeight=projection.faceHeight;
    if(eye.z<=faceHeight+.00001f)return;
    const float elevation=std::clamp(record.height,0.f,.6f);
    const float opacity=std::clamp(record.opacity,0.f,1.f);
    constexpr float discRadius=CardProjection::recordRadius,discHeight=CardProjection::recordHeight;
    const float oldTop=faceHeight+discHeight,newTop=oldTop+elevation;
    const float radiusSquared=discRadius*discRadius;
    const float radialEye=eye.x*eye.x+eye.y*eye.y-radiusSquared;
    const float invHalf=1.f/(projection.half*projection.fit);
    const float cosine=std::cos(record.angle),sine=std::sin(record.angle);
    const float lightAngle=-.9f+motion.x*.65f-motion.y*.45f-projection.view.right.z*.28f;
    const float lightX=std::cos(lightAngle),lightY=std::sin(lightAngle);
    const float bandCenter=motion.x*.55f+motion.y*.25f;
    const float shadowX=elevation*.28f,shadowY=.018f+elevation*.45f;
    const float shadowWidth=.025f+elevation*.20f;
    const float shadowStrength=.27f*opacity*std::min(1.f,elevation/.055f);
    const float contactOpacity=previous?1.f:opacity*(1.f-std::min(1.f,elevation/.055f));
    struct Hit {float t=1.e20f,x=0,y=0;bool top=false;uint32_t wall=0;};
    auto hitDisc=[&](const CardVector& ray,float top,float inverseZ){
        Hit hit;
        if(eye.z>top){
            const float t=(top-eye.z)*inverseZ;
            const float x=eye.x+t*ray.x,y=eye.y+t*ray.y;
            if(x*x+y*y<=radiusSquared){hit={t,x,y,true,0};return hit;}
        }
        const float a=ray.x*ray.x+ray.y*ray.y,b=eye.x*ray.x+eye.y*ray.y;
        if(a<=1.e-8f||b>=0.f||radialEye<=0.f)return hit;
        const float discriminant=b*b-a*radialEye;
        if(discriminant<0.f)return hit;
        const float t=(-b-std::sqrt(discriminant))/a,z=eye.z+t*ray.z;
        if(t<=0.f||z<top-discHeight||z>top)return hit;
        const float x=eye.x+t*ray.x,y=eye.y+t*ray.y;
        const float light=std::max(0.f,(x*.5f-y*.8f)/discRadius);
        const unsigned ink=unsigned(13+light*23);
        hit={t,x,y,false,0xff000000u|(ink<<16)|((ink+1)<<8)|(ink+3)};
        return hit;
    };
    auto sample=[&](const uint32_t* texture,const Hit& hit,bool turn){
        if(!hit.top)return hit.wall&0xffffffu;
        const float x=turn?hit.x*cosine+hit.y*sine:hit.x;
        const float y=turn?hit.y*cosine-hit.x*sine:hit.y;
        const auto rgb=CardBilinear(texture,size,projection.center+x*projection.half,projection.center+y*projection.half);
        return RecordDropLight(rgb,hit.x,hit.y,motion.light,lightX,lightY,bandCenter);
    };
    auto darken=[](uint32_t rgb,float shade){
        return (unsigned(((rgb>>16)&255)*shade)<<16)|
            (unsigned(((rgb>>8)&255)*shade)<<8)|unsigned((rgb&255)*shade);
    };
    const auto step=projection.rayRight*invHalf;
    for(int y=0;y<size;++y){
        const auto row=projection.Ray(-projection.center*invHalf,(y-projection.center)*invHalf);
        for(int x=0;x<size;++x){
            const auto ray=row+step*float(x);
            if(ray.z>=-1.e-6f)continue;
            const float inverseZ=1.f/ray.z,faceT=-(eye.z-faceHeight)/ray.z;
            const float sx=eye.x+faceT*ray.x,sy=eye.y+faceT*ray.y;
            const float fx=projection.center+sx*projection.half,fy=projection.center+sy*projection.half;
            if(fx<-.5f||fy<-.5f||fx>size-.5f||fy>size-.5f)continue;
            const unsigned alpha=unsigned(CardCoverage(fx,fy,size,radius)*255+.5f);
            if(!alpha)continue;
            const Hit top=hitDisc(ray,newTop,inverseZ);
            const bool topHit=top.t<faceT;
            Hit base;
            // A side wall may intersect the lower record near contact; resolve
            // depth there as well, rather than drawing a dark band through it.
            if(previous&&(!topHit||opacity<1.f||!top.top))base=hitDisc(ray,oldTop,inverseZ);
            const bool upperVisible=topHit&&top.t<=base.t;
            uint32_t rgb;
            if(upperVisible&&opacity>=1.f){
                rgb=sample(incoming,top,true);
            }else{
                float shadowPointX=sx,shadowPointY=sy;
                if(base.t<faceT){
                    rgb=sample(previous,base,false);
                    shadowPointX=base.x;shadowPointY=base.y;
                }else{
                    rgb=CardBilinear(plate,size,fx,fy);
                    const float shadowSquared=sx*sx+(sy-.018f)*(sy-.018f);
                    if(contactOpacity>0.f&&shadowSquared>(discRadius-.065f)*(discRadius-.065f)&&
                       shadowSquared<(discRadius+.065f)*(discRadius+.065f)){
                        const float shade=1.f-std::max(0.f,1.f-std::abs(std::sqrt(shadowSquared)-discRadius)/.065f)*.30f*contactOpacity;
                        rgb=darken(rgb,shade);
                    }
                }
                // A neutral soft shadow falls on the lower disc and sleeve.
                // It vanishes into the ordinary contact shadow at touchdown.
                const float dx=shadowPointX-shadowX,dy=shadowPointY-shadowY;
                const float shadowSquared=dx*dx+dy*dy;
                if(shadowStrength>0.f&&shadowSquared<(discRadius+shadowWidth)*(discRadius+shadowWidth)){
                    float coverage=std::clamp((discRadius+shadowWidth-std::sqrt(shadowSquared))/(2.f*shadowWidth),0.f,1.f);
                    coverage=coverage*coverage*(3.f-2.f*coverage);
                    rgb=darken(rgb,1.f-shadowStrength*coverage);
                }
                if(upperVisible){
                    const auto upper=sample(incoming,top,true);
                    const unsigned mix=unsigned(opacity*256.f+.5f),keep=256-mix;
                    rgb=((((rgb&0xff00ff)*keep+(upper&0xff00ff)*mix)>>8)&0xff00ff)|
                        ((((rgb&0x00ff00)*keep+(upper&0x00ff00)*mix)>>8)&0x00ff00);
                }
            }
            auto& pixel=output[y*size+x];const auto beneath=pixel;const unsigned keep=255-alpha;
            pixel=((alpha+(beneath>>24)*keep/255)<<24)|
                ((((rgb>>16)&255)*alpha/255+((beneath>>16)&255)*keep/255)<<16)|
                ((((rgb>>8)&255)*alpha/255+((beneath>>8)&255)*keep/255)<<8)|
                ((rgb&255)*alpha/255+(beneath&255)*keep/255);
        }
    }
}
void RenderHoverCard(Surface& source,Surface& destination,const HoverMotion& motion,float radius,
    const CardProjection& projection,const Surface* frosted=nullptr,const Surface* other=nullptr,
    const RecordPlacement* record=nullptr){
    int size=source.w;auto input=static_cast<const uint32_t*>(source.bits);auto output=static_cast<uint32_t*>(destination.bits);
    const bool vinyl=projection.back;
    RecordPlacement settled;
    if(vinyl&&frosted&&record&&(record->under||record->height>0.f||record->opacity<1.f)){
        if(record->under&&record->opacity<=0.f){
            RenderHoverCard(const_cast<Surface&>(*record->under),destination,motion,radius,projection,frosted,other);
            return;
        }
        if(record->height<=0.f&&record->opacity>=1.f){
            settled=*record;settled.under=nullptr;record=settled.angle==0.f?nullptr:&settled;
        }else{
            RenderRecordDrop(source,destination,motion,radius,projection,*frosted,other,*record);
            return;
        }
    }
    memset(output,0,size_t(size)*size*4);
    RenderCardEdge(vinyl&&frosted?*frosted:source,destination,projection,radius,other);
    const float invHalf=1.f/(projection.half*projection.fit);
    const auto eye=projection.eye;
    const float faceHeight=projection.faceHeight;
    const bool faceVisible=eye.z>faceHeight+.00001f;
    const bool raised=vinyl&&frosted;
    const bool placed=raised&&record;
    const float recordX=0.f;
    const float recordCos=placed?std::cos(record->angle):1.f;
    const float recordSin=placed?std::sin(record->angle):0.f;
    const float shadowOpacity=1.f;
    const bool rimBehind=other&&!vinyl&&eye.z<.85f;
    if(!faceVisible&&!raised&&!rimBehind)return;
    const auto plate=raised?static_cast<const uint32_t*>(frosted->bits):input;
    constexpr float recordRadius=CardProjection::recordRadius;
    const float rimBase=vinyl?0.f:-CardProjection::thickness-CardProjection::recordHeight;
    const float rimLo=faceHeight+rimBase,rimHi=rimLo+CardProjection::recordHeight;
    const bool topVisible=raised&&eye.z>rimHi;
    const float radiusSquared=recordRadius*recordRadius;
    const float recordEyeX=eye.x-recordX;
    const float radialEye=recordEyeX*recordEyeX+eye.y*eye.y-radiusSquared;
    RECT rimBounds{size,size,0,0};
    if(raised||rimBehind){
        for(float x:{-recordRadius,recordRadius})for(float y:{-recordRadius,recordRadius})
        for(float z:{rimBase,rimBase+CardProjection::recordHeight}){
            const auto p=projection.Project(x+recordX,y,z);
            rimBounds.left=std::min(rimBounds.left,LONG(std::floor(p.x)));
            rimBounds.right=std::max(rimBounds.right,LONG(std::ceil(p.x)));
            rimBounds.top=std::min(rimBounds.top,LONG(std::floor(p.y)));
            rimBounds.bottom=std::max(rimBounds.bottom,LONG(std::ceil(p.y)));
        }
    }
    auto rimPixel=[&](float x,float y,float z)->uint32_t{
        const float a=x*x+y*y;
        const float b=recordEyeX*x+eye.y*y;
        if(a<=1.e-8f||b>=0.f||radialEye<=0.f)return 0;
        const float discriminant=b*b-a*radialEye;
        if(discriminant<0.f)return 0;
        const float t=(-b-std::sqrt(discriminant))/a;
        const float hitZ=eye.z+t*z;
        if(t<=0.f||hitZ<rimLo||hitZ>rimHi)return 0;
        const float hitX=recordEyeX+t*x,hitY=eye.y+t*y;
        const float light=std::max(0.f,(hitX*.5f-hitY*.8f)/recordRadius);
        const unsigned ink=unsigned(13+light*23);
        return 0xff000000u|(ink<<16)|((ink+1)<<8)|(ink+3);
    };
    float bandCenter=motion.x*.55f+motion.y*.25f;
    float lightAngle=-.9f+motion.x*.65f-motion.y*.45f-projection.view.right.z*.28f;
    float lightX=std::cos(lightAngle),lightY=std::sin(lightAngle);
    const auto step=projection.rayRight*invHalf;
    const float faceDistance=eye.z-faceHeight,topDistance=eye.z-rimHi;
    for(int y=0;y<size;++y){
        float qy=(y-projection.center)*invHalf,qx=-projection.center*invHalf;
        const auto row=projection.Ray(qx,qy);
        const bool rowHasRim=y>=rimBounds.top&&y<=rimBounds.bottom;
        for(int x=0;x<size;++x){
            const auto ray=row+step*float(x);
            const float rayX=ray.x,rayY=ray.y,rayZ=ray.z;
            const bool throughRim=rowHasRim&&x>=rimBounds.left&&x<=rimBounds.right;
            auto& pixel=output[y*size+x];
            const bool throughFace=faceVisible&&rayZ<-1.e-6f;
            float sleeveX=0.f,sleeveY=0.f;
            unsigned sleeveAlpha=255;
            if(placed){
                // Clip against the actual rounded sleeve plane, not the window
                // rectangle or the elevated disc's own texture coordinates.
                if(!throughFace)continue;
                const float t=-faceDistance/rayZ;
                sleeveX=eye.x+t*rayX;sleeveY=eye.y+t*rayY;
                const float sleevePixelX=projection.center+sleeveX*projection.half;
                const float sleevePixelY=projection.center+sleeveY*projection.half;
                if(sleevePixelX<-.5f||sleevePixelY<-.5f||sleevePixelX>size-.5f||sleevePixelY>size-.5f)continue;
                sleeveAlpha=unsigned(CardCoverage(sleevePixelX,sleevePixelY,size,radius)*255+.5f);
                if(!sleeveAlpha)continue;
            }
            float sx=0.f,sy=0.f;
            bool recordTop=false;
            if(throughRim&&raised){
                if(topVisible&&rayZ<-1.e-6f){
                    const float t=-topDistance/rayZ;
                    sx=eye.x+t*rayX;
                    sy=eye.y+t*rayY;
                    const float localX=sx-recordX;
                    recordTop=localX*localX+sy*sy<=radiusSquared;
                }
                if(!recordTop){
                    const auto wall=rimPixel(rayX,rayY,rayZ);
                    if(wall){
                        const unsigned keep=255-sleeveAlpha;
                        pixel=((sleeveAlpha+(pixel>>24)*keep/255)<<24)|
                            (((((wall>>16)&255)*sleeveAlpha+((pixel>>16)&255)*keep)/255)<<16)|
                            (((((wall>>8)&255)*sleeveAlpha+((pixel>>8)&255)*keep)/255)<<8)|
                            (((wall&255)*sleeveAlpha+(pixel&255)*keep)/255);
                        continue;
                    }
                }
            }
            if(!recordTop){
                if(!throughFace){
                    if(throughRim&&rimBehind&&pixel==0)pixel=rimPixel(rayX,rayY,rayZ);
                    continue;
                }
                if(placed){sx=sleeveX;sy=sleeveY;}
                else{
                    const float t=-faceDistance/rayZ;
                    sx=eye.x+t*rayX;
                    sy=eye.y+t*rayY;
                }
            }
            float fx=projection.center+sx*projection.half,fy=projection.center+sy*projection.half;
            const bool inside=fx>=-.5f&&fy>=-.5f&&fx<=size-.5f&&fy<=size-.5f;
            unsigned alpha=placed?sleeveAlpha:recordTop?255:inside?unsigned(CardCoverage(fx,fy,size,radius)*255+.5f):0;
            if(!alpha){
                if(throughRim&&rimBehind&&pixel==0)pixel=rimPixel(rayX,rayY,rayZ);
                continue;
            }
            if(recordTop&&placed){
                const float localX=sx-recordX;
                fx=projection.center+(localX*recordCos+sy*recordSin)*projection.half;
                fy=projection.center+(sy*recordCos-localX*recordSin)*projection.half;
            }
            uint32_t rgb=CardBilinear(raised&&!recordTop?plate:input,size,fx,fy);
            if(raised&&!recordTop&&shadowOpacity>0.f){
                const float dx=sx-recordX,dy=sy-.018f;
                const float shadowSquared=dx*dx+dy*dy;
                if(shadowSquared>(recordRadius-.065f)*(recordRadius-.065f)&&
                   shadowSquared<(recordRadius+.065f)*(recordRadius+.065f)){
                    const float shade=1.f-std::max(0.f,1.f-std::abs(std::sqrt(shadowSquared)-recordRadius)/.065f)*.30f*shadowOpacity;
                    rgb=(unsigned(((rgb>>16)&255)*shade)<<16)|
                        (unsigned(((rgb>>8)&255)*shade)<<8)|unsigned((rgb&255)*shade);
                }
            }
            float band=std::max(0.f,1-std::abs(sx*.78f+sy*.42f-bandCenter)/.95f);
            band*=band;band*=band;
            float sheen=motion.light*(.012f+.26f*band);
            if(vinyl){
                const float localX=sx-recordX;
                float radial=localX*localX+sy*sy;
                const bool onRecord=!raised||recordTop;
                if(onRecord&&radial>.235f*.235f&&radial<.835f*.835f){
                    float along=localX*lightX+sy*lightY;
                    float sun=std::min(1.f,along*along/(radial+.00001f));
                    float wing=sun*sun;wing*=wing;
                    float core=wing*wing;core*=core;core*=core;
                    float ink=float((rgb&255)+((rgb>>8)&255)+((rgb>>16)&255))/3.f;
                    float groove=std::max(.35f,std::min(1.35f,(ink-8.f)*.085f));
                    float reflection=(.035f*wing+.22f*core)*(along>0?1.f:.67f)*groove;
                    if(ink>80)reflection*=.10f; // Printed lettering remains matte.
                    // Add the reflected light to the groove surface; do not wash the whole disc white.
                    unsigned b=rgb&255,g=(rgb>>8)&255,r=(rgb>>16)&255;
                    float strength=reflection*(.82f+.18f*motion.light);
                    r=std::min(255u,r+unsigned(strength*225));g=std::min(255u,g+unsigned(strength*236));b=std::min(255u,b+unsigned(strength*248));
                    rgb=(r<<16)|(g<<8)|b;sheen=0;
                }else if(onRecord&&radial<.235f*.235f){
                    sheen*=.035f;
                }else{
                    // Keep the blurred cover colors under the record free of white sheen.
                    sheen=0;
                }
            }
            unsigned highlight=unsigned(sheen*256);
            unsigned b=rgb&255,g=(rgb>>8)&255,r=(rgb>>16)&255;
            b+=((255-b)*highlight)>>8;g+=((255-g)*highlight)>>8;r+=((255-r)*highlight)>>8;
            auto underneath=pixel;unsigned keep=255-alpha;
            pixel=((alpha+((underneath>>24)*keep/255))<<24)|
                ((r*alpha/255+((underneath>>16)&255)*keep/255)<<16)|
                ((g*alpha/255+((underneath>>8)&255)*keep/255)<<8)|(b*alpha/255+(underneath&255)*keep/255);
        }
    }
}
