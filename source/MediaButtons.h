#pragma once
// Three small cached glass panels, projected with the card. No idle polling.
struct MediaButtons {
    float opacity[3]{},target[3]{},pulse[3]{};
    int playback=-1;
    std::unique_ptr<Surface> panels[2][3];
    static float X(int index){return (index-1)*.70f;}
    static float Y(int){return .72f;}
    static constexpr float halfHeight=.42f-.060f*(1.73205080757f-1.f);
    static int Edge(int size,int dpi){return Clamp(int(size*.14f),MulDiv(34,dpi,96),MulDiv(58,dpi,96));}
    void ClearImages(){for(auto& face:panels)for(auto& panel:face)panel.reset();}
    void Reset(){for(int i=0;i<3;++i)opacity[i]=target[i]=pulse[i]=0;}
    bool Visible()const{for(int i=0;i<3;++i)if(opacity[i]>.001f||target[i]>0)return true;return false;}
    bool Pending()const{for(int i=0;i<3;++i)if(std::abs(opacity[i]-target[i])>.001f||pulse[i]>.001f)return true;return false;}
    void Target(const HoverMotion& motion,bool enabled,bool requireTilt=true){
        // Tilted cards retain the reveal threshold. A static card uses its lower edge.
        for(int i=0;i<3;++i){
            bool nearby=motion.targetY>.55f&&std::abs(motion.targetX-X(i))<.34f;
            float threshold=target[i]>0?.48f:.57f; // Hysteresis avoids flicker at the reveal edge.
            target[i]=enabled&&motion.targetLight>0&&(!requireTilt||motion.y>threshold)&&nearby?1.f:0.f;
        }
    }
    bool Step(float milliseconds){
        float k=1-std::exp(-std::min(80.f,milliseconds)/70.f);
        for(int i=0;i<3;++i){opacity[i]+=(target[i]-opacity[i])*k;pulse[i]*=1-k;if(std::abs(opacity[i]-target[i])<.001f)opacity[i]=target[i];if(pulse[i]<.001f)pulse[i]=0;}
        return Pending();
    }
    void SetPlayback(int value){if(value==playback)return;playback=value;panels[0][1].reset();panels[1][1].reset();}
    static bool LocalPoint(const CardProjection& p,float x,float y,float& u,float& v){
        return p.FacePoint(x,y,u,v);
    }
    float ShapeDistance(float x,float y,int edge,int index)const{
        x-=(edge-1)*.5f;y-=(edge-1)*.5f;
        if(index==1&&playback!=0){
            auto pill=[&](float center){float qx=std::abs(x-center)-edge*.085f+edge*.08f,qy=std::abs(y)-edge*halfHeight+edge*.08f;return std::hypot(std::max(0.f,qx),std::max(0.f,qy))+std::min(0.f,std::max(qx,qy))-edge*.08f;};
            return std::min(pill(-edge*.16f),pill(edge*.16f));
        }
        // Equilateral triangle, inset then rounded: identical curvature at all corners.
        constexpr float k=1.73205080757f;float rounding=edge*.060f,r=edge*.42f-rounding*k;
        float px=-y,py=index==0?-x:x;
        px=std::abs(px)-r;py+=r/k;
        if(px+k*py>0){float tx=(px-k*py)*.5f;py=(-k*px-py)*.5f;px=tx;}
        px-=std::max(-2*r,std::min(0.f,px));
        return -std::hypot(px,py)*(py<0?-1.f:1.f)-rounding;
    }
    float Coverage(float x,float y,int edge,int index)const{return std::max(0.f,std::min(1.f,.5f-ShapeDistance(x,y,edge,index)));}
    int Hit(const CardProjection& projection,int size,int dpi,float x,float y)const{
        float u,v;if(!LocalPoint(projection,x,y,u,v))return 0;int edge=Edge(size,dpi);
        for(int i=0;i<3;++i)if(opacity[i]>=.55f&&target[i]>0){
            float bx=(u-X(i))*size*.5f+(edge-1)*.5f,by=(v-Y(i))*size*.5f+(edge-1)*.5f;
            if(Coverage(bx,by,edge,i)>.5f||(i==1&&playback!=0&&std::abs(bx-(edge-1)*.5f)<edge*.245f&&std::abs(by-(edge-1)*.5f)<edge*halfHeight))return i+1;
        }
        return 0;
    }
    std::unique_ptr<Surface> Build(Surface& face,int index,int edge){
        Surface crop(edge,edge);int cx=int((X(index)*.5f+.5f)*face.w),cy=int((Y(index)*.5f+.5f)*face.w);
        BitBlt(crop.dc,0,0,edge,edge,face.dc,Clamp(cx-edge/2,0,face.w-edge),Clamp(cy-edge/2,0,face.h-edge),SRCCOPY);
        auto blur=Scaled(crop,10);auto panel=Scaled(*blur,edge*4);
        int n=panel->w;auto pixels=static_cast<uint32_t*>(panel->bits);
        for(int y=0;y<n;++y)for(int x=0;x<n;++x){
            auto color=pixels[y*n+x];float gloss=std::max(0.f,1.f-float(y)/n)*10.f;
            unsigned r=unsigned(((color>>16)&255)*.12f+214+gloss),g=unsigned(((color>>8)&255)*.12f+214+gloss),b=unsigned((color&255)*.12f+214+gloss);
            pixels[y*n+x]=0xff000000|(r<<16)|(g<<8)|b;
        }
        return Scaled(*panel,edge);
    }
    void Render(Surface& face,Surface& frame,const CardProjection& projection,int dpi,bool back){
        int size=frame.w,edge=Edge(size,dpi);auto output=static_cast<uint32_t*>(frame.bits);
        for(int i=0;i<3;++i){
            if(opacity[i]<=.001f)continue;
            auto& panel=panels[back?1:0][i];if(!panel||panel->w!=edge)panel=Build(face,i,edge);
            float half=float(edge)/size;float minX=float(size),minY=float(size),maxX=0,maxY=0;
            for(float dx:{-half,half})for(float dy:{-half,half}){auto q=projection.Project(X(i)+dx,Y(i)+dy);minX=std::min(minX,q.x);minY=std::min(minY,q.y);maxX=std::max(maxX,q.x);maxY=std::max(maxY,q.y);}
            auto texture=static_cast<const uint32_t*>(panel->bits);
            for(int y=Clamp(int(minY)-3,0,size-1);y<=Clamp(int(maxY)+3,0,size-1);++y)
            for(int x=Clamp(int(minX)-3,0,size-1);x<=Clamp(int(maxX)+3,0,size-1);++x){
                float u,v;if(!LocalPoint(projection,float(x),float(y),u,v))continue;
                float bx=(u-X(i))*size*.5f+(edge-1)*.5f,by=(v-Y(i))*size*.5f+(edge-1)*.5f;
                float distance=ShapeDistance(bx,by,edge,i),coverage=Coverage(bx,by,edge,i);
                auto under=output[y*size+x];if((under>>24)<240)continue;
                if(coverage<=0){
                    float shadow=std::max(0.f,1.f-distance/3.5f)*opacity[i]*.16f;
                    if(shadow>0){unsigned keep=unsigned((1-shadow)*255);output[y*size+x]=(under&0xff000000)|(((((under>>16)&255)*keep/255))<<16)|(((((under>>8)&255)*keep/255))<<8)|((under&255)*keep/255);}
                    continue;
                }
                auto color=CardBilinear(texture,edge,bx,by);
                float gloss=std::max(0.f,1.f-std::abs((bx*.45f+by)/edge-.35f)*2.5f);gloss=gloss*gloss*gloss;
                unsigned shine=unsigned((.16f*gloss+.12f*pulse[i])*255),alpha=unsigned(coverage*opacity[i]*245);
                unsigned channels[3];for(int c=0;c<3;++c){unsigned value=(color>>(c*8))&255;value+=(255-value)*shine/255;channels[c]=(value*alpha+((under>>(c*8))&255)*(255-alpha))/255;}
                output[y*size+x]=(under&0xff000000)|(channels[2]<<16)|(channels[1]<<8)|channels[0];
            }
        }
    }
};
