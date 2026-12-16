#pragma once
#include "CardFlip.h"
#include "VinylTexture.h"
#include <array>

uint32_t CardCodepoint(const std::wstring& text,size_t& at){
    uint32_t value=text[at++];
    if(value>=0xd800&&value<=0xdbff&&at<text.size()&&text[at]>=0xdc00&&text[at]<=0xdfff)
        value=0x10000+((value-0xd800)<<10)+(text[at++]-0xdc00);
    return value;
}
// Keep diacritics, emoji modifiers, variation selectors, flags and ZWJ sequences
// attached when fitting or shortening an arc; never split a UTF-16 surrogate pair.
std::vector<std::wstring> CardLetters(const std::wstring& text){
    std::vector<std::wstring> result;
    bool join=false;unsigned regionalCount=0;
    for(size_t i=0;i<text.size();){
        size_t start=i;uint32_t value=CardCodepoint(text,i);
        WORD types[2]{};GetStringTypeW(CT_CTYPE3,text.data()+start,int(i-start),types);
        bool regional=value>=0x1f1e6&&value<=0x1f1ff;
        bool combining=(types[0]&(C3_NONSPACING|C3_DIACRITIC|C3_VOWELMARK))!=0
            ||(value>=0xfe00&&value<=0xfe0f)||(value>=0xe0100&&value<=0xe01ef)
            ||(value>=0x1f3fb&&value<=0x1f3ff)||(value>=0xe0020&&value<=0xe007f)||value==0x200d;
        auto part=text.substr(start,i-start);
        if(!result.empty()&&(combining||join||(regional&&(regionalCount%2))))result.back()+=part;
        else result.push_back(part);
        join=value==0x200d;regionalCount=regional?regionalCount+1:0;
    }
    return result;
}
bool CardKana(uint32_t value){
    return (value>=0x3040&&value<=0x30ff)||(value>=0x31f0&&value<=0x31ff)
        ||(value>=0xff66&&value<=0xff9f)||(value>=0x1b000&&value<=0x1b16f);
}
bool CardJapaneseText(const std::wstring& text){
    for(size_t i=0;i<text.size();)if(CardKana(CardCodepoint(text,i)))return true;
    return false;
}
enum class CardFontKind {Latin,Chinese,Japanese,Korean,Emoji,Count};
CardFontKind CardLetterFont(const std::wstring& letter,bool japanese){
    CardFontKind kind=CardFontKind::Latin;
    for(size_t i=0;i<letter.size();){
        uint32_t value=CardCodepoint(letter,i);
        if((value>=0x1f000&&value<=0x1faff)||value==0xfe0f)return CardFontKind::Emoji;
        if(CardKana(value))kind=CardFontKind::Japanese;
        else if((value>=0x1100&&value<=0x11ff)||(value>=0x3130&&value<=0x318f)||(value>=0xac00&&value<=0xd7af))kind=CardFontKind::Korean;
        else if((value>=0x3000&&value<=0x303f)||(value>=0x3400&&value<=0x9fff)
            ||(value>=0xf900&&value<=0xfaff)||(value>=0xff01&&value<=0xff60)||(value>=0x20000&&value<=0x323af))
            kind=japanese?CardFontKind::Japanese:CardFontKind::Chinese;
    }
    return kind;
}
struct CardArcFonts {
    HDC dc;HGDIOBJ original;int size=0,weight=FW_NORMAL;
    std::array<HFONT,size_t(CardFontKind::Count)> fonts{};
    explicit CardArcFonts(HDC context):dc(context),original(GetCurrentObject(context,OBJ_FONT)){}
    ~CardArcFonts(){Clear();}
    void Clear(){SelectObject(dc,original);for(auto& font:fonts){if(font)DeleteObject(font);font=nullptr;}}
    void Reset(int pixels,int fontWeight){Clear();size=pixels;weight=fontWeight;}
    void Select(CardFontKind kind){
        constexpr const wchar_t* families[]={L"Segoe UI",L"Microsoft YaHei",L"Yu Gothic UI",L"Malgun Gothic",L"Segoe UI Emoji"};
        auto index=size_t(kind);auto& font=fonts[index];
        if(!font)font=CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,families[index]);
        // GDI's installed-font substitution and font linking cover other scripts.
        SelectObject(dc,font?font:GetStockObject(DEFAULT_GUI_FONT));
    }
};
void CardArcText(HDC dc,const std::wstring& text,int size,bool bottom){
    if(text.empty())return;
    constexpr float pi=3.14159265359f;
    float radius=size*.348f,available=radius*2.58f;
    const int minimumFont=std::max(20,int(size*.034f));
    int fontSize=std::max(minimumFont,int(size*(bottom?.055f:.075f)));
    CardArcFonts fonts(dc);
    auto letters=CardLetters(text);std::vector<int> widths;
    const bool japanese=CardJapaneseText(text);
    auto select=[&](const std::wstring& letter){fonts.Select(CardLetterFont(letter,japanese));};
    float total=0,spacing=std::max(.35f,size*.0007f);
    auto measure=[&]{widths.clear();total=0;for(auto& letter:letters){select(letter);SIZE extent{};GetTextExtentPoint32W(dc,letter.c_str(),int(letter.size()),&extent);if(!widths.empty())total+=spacing;widths.push_back(extent.cx);total+=extent.cx;}};
    for(;;){
        fonts.Reset(fontSize,bottom?FW_NORMAL:FW_SEMIBOLD);
        measure();
        if(total<=available||fontSize<=minimumFont)break;
        fontSize=std::max(minimumFont,std::min(fontSize-1,int(fontSize*available/total)-1));
    }
    if(total>available){
        select(L"…");SIZE ellipsis{};GetTextExtentPoint32W(dc,L"…",1,&ellipsis);
        while(!letters.empty()&&total+ellipsis.cx+spacing>available){total-=widths.back()+(letters.size()>1?spacing:0);widths.pop_back();letters.pop_back();}
        total+=ellipsis.cx+(letters.empty()?0:spacing);letters.push_back(L"…");widths.push_back(ellipsis.cx);
    }
    int state=SaveDC(dc);SetGraphicsMode(dc,GM_ADVANCED);SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,RGB(255,255,255));SetTextAlign(dc,TA_CENTER|TA_BASELINE);
    float advance=0,center=(size-1)*.5f;
    for(size_t i=0;i<letters.size();++i){
        select(letters[i]);TEXTMETRICW metric{};GetTextMetricsW(dc,&metric);
        float glyphWidth=float(widths[i]);
        float offset=(advance+glyphWidth*.5f-total*.5f)/radius;
        float angle=bottom?pi*.5f-offset:-pi*.5f+offset;
        float turn=bottom?angle-pi*.5f:angle+pi*.5f;
        float c=std::cos(turn),s=std::sin(turn);
        XFORM transform{c,s,-s,c,center+radius*std::cos(angle),center+radius*std::sin(angle)};
        SetWorldTransform(dc,&transform);
        TextOutW(dc,0,(metric.tmAscent-metric.tmDescent)/2,letters[i].c_str(),int(letters[i].size()));
        advance+=glyphWidth+spacing;
    }
    RestoreDC(dc,state);
}

std::unique_ptr<Surface> BuildCardBack(Surface& cover,const std::wstring& title,const std::wstring& artist,Surface* frosted=nullptr){
    const int size=cover.w,smallSize=std::min(96,size);
    auto blurTile=Scaled(cover,smallSize);auto src=static_cast<uint32_t*>(blurTile->bits);
    std::vector<uint32_t> temporary(size_t(smallSize)*smallSize);
    // A separable blur on a small image keeps the expensive work off animation frames.
    for(int pass=0;pass<3;++pass){
        for(int y=0;y<smallSize;++y)for(int x=0;x<smallSize;++x){
            unsigned r=0,g=0,b=0;
            for(int k=-4;k<=4;++k){auto p=src[y*smallSize+Clamp(x+k,0,smallSize-1)];r+=(p>>16)&255;g+=(p>>8)&255;b+=p&255;}
            temporary[y*smallSize+x]=((r/9)<<16)|((g/9)<<8)|(b/9);
        }
        for(int y=0;y<smallSize;++y)for(int x=0;x<smallSize;++x){
            unsigned r=0,g=0,b=0;
            for(int k=-4;k<=4;++k){auto p=temporary[Clamp(y+k,0,smallSize-1)*smallSize+x];r+=(p>>16)&255;g+=(p>>8)&255;b+=p&255;}
            src[y*smallSize+x]=((r/9)<<16)|((g/9)<<8)|(b/9);
        }
    }
    auto result=Scaled(*blurTile,size);auto pixels=static_cast<uint32_t*>(result->bits);
    // Mirror the blurred cover on the reverse. The record label is a separate print.
    for(int y=0;y<size;++y)for(int x=0;x<size/2;++x)std::swap(pixels[y*size+x],pixels[y*size+size-1-x]);
    const float center=(size-1)*.5f,half=size*.5f,discRadius=.835f,labelRadius=.235f;
    auto album=static_cast<uint32_t*>(cover.bits);
    // Groove colors only depend on distance to the center. Share them across
    // the eight symmetric sections of the record while building this texture.
    const size_t halfPixels=(size+1)/2;
    std::vector<uint32_t> grooveColors(halfPixels*(halfPixels+1)/2);
    for(int y=0;y<size;++y)for(int x=0;x<size;++x){
        float px=(x-center)/half,py=(y-center)/half,radius=std::sqrt(px*px+py*py);
        const auto blurred=pixels[y*size+x];
        // Soft contact shadow behind the record, with a small downward offset.
        float shadowR=std::sqrt(px*px+(py-.018f)*(py-.018f));
        float shadow=std::max(0.f,1.f-std::abs(shadowR-discRadius)/.065f)*.30f;
        const float light=1.f-shadow;
        int r=int(((blurred>>16)&255)*light);
        int g=int(((blurred>>8)&255)*light);
        int b=int((blurred&255)*light);
        // Keep the sleeve clean: the renderer places the contact shadow under
        // the current disc position, including while changing records.
        if(frosted)static_cast<uint32_t*>(frosted->bits)[y*size+x]=0xff000000u|(blurred&0xffffffu);
        if(radius<discRadius){
            if(radius<labelRadius){
                float u=px/labelRadius*.5f+.5f,v=py/labelRadius*.5f+.5f;
                auto color=album[Clamp(int(v*(size-1)),0,size-1)*size+Clamp(int(u*(size-1)),0,size-1)];
                r=int(((color>>16)&255)*.72f+24);g=int(((color>>8)&255)*.72f+24);b=int((color&255)*.72f+24);
                if(radius>labelRadius-.009f){r=int(r*.65f);g=int(g*.65f);b=int(b*.65f);}
            }else{
                const auto dx=size_t(std::abs(x-center)),dy=size_t(std::abs(y-center));
                const auto major=std::max(dx,dy),minor=std::min(dx,dy);
                auto& ink=grooveColors[major*(major+1)/2+minor];
                if(!ink)ink=VinylBaseColor(radius,half);
                r=(ink>>16)&255;g=(ink>>8)&255;b=ink&255;
            }
            if(radius<.020f){r=g=b=9;}
            else if(radius<.028f){r=g=b=91;}
        }
        pixels[y*size+x]=0xff000000|(Clamp(r,0,255)<<16)|(Clamp(g,0,255)<<8)|Clamp(b,0,255);
    }
    // Supersample only the lettering once, then blend the coverage mask into the cached texture.
    // This avoids jagged, individually rotated small glyphs without any per-frame font work.
    Surface lettering(size*2,size*2);memset(lettering.bits,0,size_t(size)*size*16);
    CardArcText(lettering.dc,title,size*2,false);CardArcText(lettering.dc,artist,size*2,true);
    auto mask=static_cast<const uint32_t*>(lettering.bits);
    for(int y=0;y<size;++y)for(int x=0;x<size;++x){
        int at=y*2*lettering.w+x*2;
        unsigned coverage=((mask[at]&255)+(mask[at+1]&255)+(mask[at+lettering.w]&255)+(mask[at+lettering.w+1]&255)+2)/4;
        auto p=pixels[y*size+x];unsigned keep=255-coverage;
        pixels[y*size+x]=0xff000000|(((((p>>16)&255)*keep+224*coverage)/255)<<16)|(((((p>>8)&255)*keep+223*coverage)/255)<<8)|(((p&255)*keep+217*coverage)/255);
    }
    return result;
}
