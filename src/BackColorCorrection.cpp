#include "UiText.h"
#include "BackColorCorrection.h"
#include "BarcodeDetector.h"
#include <cstdio>
#include <limits>
#include <type_traits>

namespace miau {
namespace {

constexpr wchar_t kBackColorCorrectionVersion[] = L"2";

std::wstring ReadIni(const std::filesystem::path& path,const wchar_t* key,const wchar_t* fallback=L"") {
    wchar_t buffer[256]{};
    GetPrivateProfileStringW(L"BackColor",key,fallback,buffer,static_cast<DWORD>(std::size(buffer)),path.c_str());
    return buffer;
}

bool WriteIni(const std::filesystem::path& path,const wchar_t* key,const std::wstring& value) {
    return WritePrivateProfileStringW(L"BackColor",key,value.c_str(),path.c_str())!=FALSE;
}

template<typename T>
std::wstring Number(T value) {
    wchar_t buffer[96]{};
    if constexpr (std::is_floating_point_v<T>)
        swprintf_s(buffer,L"%.6f",double(value));
    else
        swprintf_s(buffer,L"%lld",static_cast<long long>(value));
    return buffer;
}

bool SourceStamp(const std::filesystem::path& path,uintmax_t& size,long long& writeStamp) {
    std::error_code ec;
    size=std::filesystem::file_size(path,ec);
    if(ec) return false;
    const auto time=std::filesystem::last_write_time(path,ec);
    if(ec) return false;
    writeStamp=static_cast<long long>(time.time_since_epoch().count());
    return true;
}

float ParseFloat(const std::wstring& value,float fallback) {
    wchar_t* end=nullptr;
    const double parsed=wcstod(value.c_str(),&end);
    if(end==value.c_str() || *end || !std::isfinite(parsed)) return fallback;
    return static_cast<float>(parsed);
}

long long ParseI64(const std::wstring& value,long long fallback) {
    wchar_t* end=nullptr;
    const long long parsed=wcstoll(value.c_str(),&end,10);
    return (end==value.c_str() || *end)?fallback:parsed;
}

uintmax_t ParseU64(const std::wstring& value,uintmax_t fallback) {
    wchar_t* end=nullptr;
    const unsigned long long parsed=wcstoull(value.c_str(),&end,10);
    return (end==value.c_str() || *end)?fallback:static_cast<uintmax_t>(parsed);
}

uint8_t Median(std::vector<uint8_t>& values) {
    if(values.empty()) return 0;
    const size_t middle=values.size()/2;
    std::nth_element(values.begin(),values.begin()+middle,values.end());
    return values[middle];
}

uint8_t ChannelSpread(uint8_t r,uint8_t g,uint8_t b) {
    return std::max({r,g,b})-std::min({r,g,b});
}

struct SamplePixel { uint8_t r=0,g=0,b=0,luma=0; };

bool FindCalibrationBarcode(Gdiplus::Bitmap& source,Gdiplus::RectF& normalized,float& confidence) {
    confidence=0.0f;
    int strictRun=0;
    if(ContainsBarcode(source,&strictRun,&normalized)) {
        confidence=std::clamp(0.58f+(float(strictRun)-8.0f)*0.055f,0.58f,1.0f);
        return true;
    }

    // The artwork downloader intentionally uses a conservative barcode test.
    // Manual color calibration can be slightly more permissive because it has a
    // second contrast check and never runs without the user's explicit click.
    constexpr int side=640;
    Gdiplus::Bitmap scaled(side,side,PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&scaled);
    graphics.Clear(Gdiplus::Color(255,255,255,255));
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.DrawImage(&source,Gdiplus::Rect(0,0,side,side));
    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0,0,side,side);
    if(scaled.LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) return false;
    std::vector<uint8_t> grey(size_t(side)*side);
    for(int y=0;y<side;++y) {
        const auto* row=static_cast<const uint8_t*>(data.Scan0)+y*data.Stride;
        for(int x=0;x<side;++x) {
            const auto* px=row+x*4;
            grey[size_t(y)*side+x]=static_cast<uint8_t>((29*px[0]+150*px[1]+77*px[2])>>8);
        }
    }
    scaled.UnlockBits(&data);

    float bestScore=0.0f;
    Gdiplus::RectF best{};
    constexpr std::array<int,6> widths{50,70,90,120,160,200};
    for(bool transposed:{false,true}) {
        auto at=[&](int x,int y)->int {
            return grey[size_t(transposed?x:y)*side+(transposed?y:x)];
        };
        for(int y=8;y<side-32;y+=5) {
            std::array<int,side+1> edgePrefix{},darkPrefix{},brightPrefix{};
            for(int x=2;x<side-2;++x) {
                int persistent=0,dark=0,bright=0;
                for(int dy=0;dy<24;++dy) {
                    if(std::abs(at(x+1,y+dy)-at(x-1,y+dy))>28) ++persistent;
                }
                for(int dy=8;dy<16;++dy) {
                    const int value=at(x,y+dy);
                    dark+=value<95;
                    bright+=value>165;
                }
                edgePrefix[x+1]=edgePrefix[x]+(persistent>=10?1:0);
                darkPrefix[x+1]=darkPrefix[x]+dark;
                brightPrefix[x+1]=brightPrefix[x]+bright;
            }
            // Extend prefixes through the untouched boundary positions.
            for(int x=side-2;x<side;++x) {
                edgePrefix[x+1]=edgePrefix[x];
                darkPrefix[x+1]=darkPrefix[x];
                brightPrefix[x+1]=brightPrefix[x];
            }
            for(const int width:widths) {
                for(int x=2;x+width<side-2;x+=3) {
                    const int edges=edgePrefix[x+width]-edgePrefix[x];
                    const float edgeDensity=float(edges)/float(width);
                    if(edgeDensity<0.32f) continue;
                    const int sampleCount=width*8;
                    const float darkFraction=float(darkPrefix[x+width]-darkPrefix[x])/float(sampleCount);
                    const float brightFraction=float(brightPrefix[x+width]-brightPrefix[x])/float(sampleCount);
                    if(darkFraction<0.08f || brightFraction<0.18f) continue;
                    const float score=edgeDensity*0.75f+
                        std::min(darkFraction/0.25f,1.0f)*0.10f+
                        std::min(brightFraction/0.50f,1.0f)*0.15f;
                    if(score<=bestScore) continue;
                    bestScore=score;
                    constexpr float inv=1.0f/float(side);
                    if(!transposed) best=Gdiplus::RectF(x*inv,y*inv,width*inv,24.0f*inv);
                    else best=Gdiplus::RectF(y*inv,x*inv,24.0f*inv,width*inv);
                }
            }
        }
    }
    if(bestScore<0.76f) return false;
    normalized=best;
    confidence=std::clamp(0.55f+(bestScore-0.76f)*1.8f,0.55f,0.96f);
    return true;
}


} // namespace

std::filesystem::path BackColorCorrectionPath(const std::filesystem::path& backPath) {
    auto result=backPath;
    result += L".miau-color.ini";
    return result;
}

static std::filesystem::path BackColorDisabledPath(const std::filesystem::path& backPath) {
    auto result=backPath;
    result += L".miau-color-disabled.ini";
    return result;
}

static bool StampMatches(const std::filesystem::path& source,const std::filesystem::path& stateFile) {
    std::error_code ec;
    if(!std::filesystem::is_regular_file(stateFile,ec) || ec) return false;
    if(ReadIni(stateFile,L"Version",L"0")!=L"1") return false;
    uintmax_t sourceSize=0;
    long long sourceWrite=0;
    if(!SourceStamp(source,sourceSize,sourceWrite)) return false;
    return ParseU64(ReadIni(stateFile,L"SourceSize"),std::numeric_limits<uintmax_t>::max())==sourceSize &&
        ParseI64(ReadIni(stateFile,L"SourceWrite"),std::numeric_limits<long long>::min())==sourceWrite;
}

bool LoadSavedBackColorCorrection(const std::filesystem::path& backPath,BackColorCorrection& out) {
    out={};
    if(backPath.empty()) return false;
    const auto sidecar=BackColorCorrectionPath(backPath);
    std::error_code ec;
    if(!std::filesystem::is_regular_file(sidecar,ec)) return false;
    if(ReadIni(sidecar,L"Version",L"0")!=kBackColorCorrectionVersion) return false;

    uintmax_t sourceSize=0;
    long long sourceWrite=0;
    if(!SourceStamp(backPath,sourceSize,sourceWrite)) return false;
    if(ParseU64(ReadIni(sidecar,L"SourceSize"),std::numeric_limits<uintmax_t>::max())!=sourceSize) return false;
    if(ParseI64(ReadIni(sidecar,L"SourceWrite"),std::numeric_limits<long long>::min())!=sourceWrite) return false;

    out.black[0]=ParseFloat(ReadIni(sidecar,L"BlackR"),-1.0f);
    out.black[1]=ParseFloat(ReadIni(sidecar,L"BlackG"),-1.0f);
    out.black[2]=ParseFloat(ReadIni(sidecar,L"BlackB"),-1.0f);
    out.white[0]=ParseFloat(ReadIni(sidecar,L"WhiteR"),-1.0f);
    out.white[1]=ParseFloat(ReadIni(sidecar,L"WhiteG"),-1.0f);
    out.white[2]=ParseFloat(ReadIni(sidecar,L"WhiteB"),-1.0f);
    out.confidence=ParseFloat(ReadIni(sidecar,L"Confidence"),0.0f);
    for(int c=0;c<3;++c) {
        if(out.black[c]<0.0f || out.black[c]>255.0f || out.white[c]<0.0f || out.white[c]>255.0f ||
            out.white[c]-out.black[c]<45.0f) return false;
    }
    return out.confidence>=0.45f && out.confidence<=1.0f;
}

bool SaveBackColorCorrection(const std::filesystem::path& backPath,const BackColorCorrection& correction) {
    if(backPath.empty()) return false;
    uintmax_t sourceSize=0;
    long long sourceWrite=0;
    if(!SourceStamp(backPath,sourceSize,sourceWrite)) return false;
    const auto sidecar=BackColorCorrectionPath(backPath);
    bool ok=true;
    ok &= WriteIni(sidecar,L"Version",kBackColorCorrectionVersion);
    ok &= WriteIni(sidecar,L"SourceSize",Number(sourceSize));
    ok &= WriteIni(sidecar,L"SourceWrite",Number(sourceWrite));
    ok &= WriteIni(sidecar,L"BlackR",Number(correction.black[0]));
    ok &= WriteIni(sidecar,L"BlackG",Number(correction.black[1]));
    ok &= WriteIni(sidecar,L"BlackB",Number(correction.black[2]));
    ok &= WriteIni(sidecar,L"WhiteR",Number(correction.white[0]));
    ok &= WriteIni(sidecar,L"WhiteG",Number(correction.white[1]));
    ok &= WriteIni(sidecar,L"WhiteB",Number(correction.white[2]));
    ok &= WriteIni(sidecar,L"Confidence",Number(correction.confidence));
    if(ok) ClearAutomaticBackColorCorrectionDisabled(backPath);
    return ok;
}

bool RemoveBackColorCorrection(const std::filesystem::path& backPath) {
    std::error_code ec;
    const auto sidecar=BackColorCorrectionPath(backPath);
    if(!std::filesystem::exists(sidecar,ec)) return true;
    return std::filesystem::remove(sidecar,ec) && !ec;
}

bool IsAutomaticBackColorCorrectionDisabled(const std::filesystem::path& backPath) {
    if(backPath.empty()) return false;
    return StampMatches(backPath,BackColorDisabledPath(backPath));
}

bool ClearAutomaticBackColorCorrectionDisabled(const std::filesystem::path& backPath) {
    if(backPath.empty()) return false;
    std::error_code ec;
    const auto path=BackColorDisabledPath(backPath);
    if(!std::filesystem::exists(path,ec)) return true;
    return std::filesystem::remove(path,ec) && !ec;
}

bool DisableAutomaticBackColorCorrection(const std::filesystem::path& backPath) {
    if(backPath.empty()) return false;
    uintmax_t sourceSize=0;
    long long sourceWrite=0;
    if(!SourceStamp(backPath,sourceSize,sourceWrite)) return false;
    if(!RemoveBackColorCorrection(backPath)) return false;
    const auto state=BackColorDisabledPath(backPath);
    bool ok=true;
    ok &= WriteIni(state,L"Version",L"1");
    ok &= WriteIni(state,L"SourceSize",Number(sourceSize));
    ok &= WriteIni(state,L"SourceWrite",Number(sourceWrite));
    return ok;
}

BackColorAnalysis EnsureAutomaticBackColorCorrection(const std::filesystem::path& backPath) {
    BackColorAnalysis result;
    BackColorCorrection saved{};
    if(LoadSavedBackColorCorrection(backPath,saved)) {
        result.success=true;
        result.correction=saved;
        result.message=Tr(L"Corrección de color del back ya disponible");
        return result;
    }
    if(IsAutomaticBackColorCorrectionDisabled(backPath)) {
        result.message=Tr(L"Corrección automática del back revertida por el usuario");
        return result;
    }
    // Automatic mode only corrects when the same verified detector used by
    // Back/Tray classification positively identifies a barcode. The detector
    // now has a strict pass plus a persistence-verified small-barcode pass.
    Gdiplus::Bitmap source(backPath.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || !source.GetWidth() || !source.GetHeight()) {
        result.message=Tr(L"No se pudo abrir el Back para comprobar el código de barras");
        return result;
    }
    if(!ContainsBarcode(source)) {
        result.message=Tr(L"No se detectó código de barras; se conserva el color original");
        return result;
    }
    result=AnalyzeBackColor(backPath);
    if(result.success && !SaveBackColorCorrection(backPath,result.correction)) {
        result.success=false;
        result.message=Tr(L"Se calculó la corrección del back, pero no se pudo guardar");
    }
    return result;
}

BackColorAnalysis AnalyzeBackColor(const std::filesystem::path& backPath) {
    BackColorAnalysis result;
    if(backPath.empty()) { result.message=Tr(L"No hay imagen trasera"); return result; }
    std::error_code ec;
    if(!std::filesystem::is_regular_file(backPath,ec)) { result.message=Tr(L"No se encontró el archivo del back"); return result; }

    Gdiplus::Bitmap source(backPath.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) {
        result.message=Tr(L"No se pudo abrir la imagen trasera");
        return result;
    }

    float detectorConfidence=0.0f;
    Gdiplus::RectF barcode{};
    if(!FindCalibrationBarcode(source,barcode,detectorConfidence)) {
        result.message=Tr(L"No encontré un código de barras suficientemente claro en el back");
        return result;
    }

    // The detector proves persistence using a narrow cross-section. Expand only
    // modestly around the barcode so we see the actual black bars and their
    // white substrate, but avoid drifting into the surrounding cover design.
    float x0=barcode.X, y0=barcode.Y, x1=barcode.X+barcode.Width, y1=barcode.Y+barcode.Height;
    if(barcode.Width>=barcode.Height) {
        const float wanted=std::max(barcode.Height*2.2f,barcode.Width*0.18f);
        const float cy=(y0+y1)*0.5f;
        y0=cy-wanted*0.5f; y1=cy+wanted*0.5f;
    } else {
        const float wanted=std::max(barcode.Width*2.2f,barcode.Height*0.18f);
        const float cx=(x0+x1)*0.5f;
        x0=cx-wanted*0.5f; x1=cx+wanted*0.5f;
    }
    x0=std::clamp(x0,0.0f,1.0f); y0=std::clamp(y0,0.0f,1.0f);
    x1=std::clamp(x1,0.0f,1.0f); y1=std::clamp(y1,0.0f,1.0f);

    const int width=static_cast<int>(source.GetWidth()), height=static_cast<int>(source.GetHeight());
    const int sx0=std::clamp(int(std::floor(x0*width)),0,width-1);
    const int sy0=std::clamp(int(std::floor(y0*height)),0,height-1);
    const int sx1=std::clamp(int(std::ceil(x1*width)),sx0+1,width);
    const int sy1=std::clamp(int(std::ceil(y1*height)),sy0+1,height);
    const int sampleW=sx1-sx0, sampleH=sy1-sy0;
    if(sampleW<8 || sampleH<8) { result.message=Tr(L"El código detectado es demasiado pequeño para calibrar"); return result; }

    Gdiplus::Rect lockRect(sx0,sy0,sampleW,sampleH);
    Gdiplus::BitmapData data{};
    if(source.LockBits(&lockRect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) {
        result.message=Tr(L"No se pudo leer la zona del código de barras");
        return result;
    }

    const size_t area=size_t(sampleW)*size_t(sampleH);
    const int step=std::max(1,int(std::sqrt(double(area)/120000.0)));
    std::vector<SamplePixel> samples;
    samples.reserve(area/size_t(step*step)+1);
    const auto* scan=static_cast<const uint8_t*>(data.Scan0);
    const int stride=data.Stride;
    for(int y=0;y<sampleH;y+=step) {
        const uint8_t* row=stride>=0 ? scan+size_t(y)*size_t(stride)
                                     : scan+size_t(sampleH-1-y)*size_t(-stride);
        for(int x=0;x<sampleW;x+=step) {
            const uint8_t* p=row+x*4;
            SamplePixel s;
            s.b=p[0]; s.g=p[1]; s.r=p[2];
            s.luma=static_cast<uint8_t>((29*s.b+150*s.g+77*s.r)>>8);
            samples.push_back(s);
        }
    }
    source.UnlockBits(&data);
    if(samples.size()<120) { result.message=Tr(L"No hay suficientes píxeles útiles en el código de barras"); return result; }

    std::vector<uint8_t> lumas; lumas.reserve(samples.size());
    for(const auto& s:samples) lumas.push_back(s.luma);
    auto percentile=[&](double p) {
        const size_t index=std::min(lumas.size()-1,size_t(std::lround((lumas.size()-1)*p)));
        std::nth_element(lumas.begin(),lumas.begin()+index,lumas.end());
        return lumas[index];
    };
    const uint8_t darkLimit=percentile(0.10);
    const uint8_t lightLimit=percentile(0.90);
    if(int(lightLimit)-int(darkLimit)<70) {
        result.message=Tr(L"El código de barras no tiene suficiente contraste para una corrección segura");
        return result;
    }

    std::array<std::vector<uint8_t>,3> darkChannels,lightChannels;
    for(auto& v:darkChannels) v.reserve(samples.size()/4);
    for(auto& v:lightChannels) v.reserve(samples.size()/4);
    const int darkNeutralLimit=std::clamp((int(lightLimit)-int(darkLimit))/4+8,12,26);
    const int lightNeutralLimit=20;
    for(const auto& s:samples) {
        const int spread=ChannelSpread(s.r,s.g,s.b);
        if(s.luma<=darkLimit && spread<=darkNeutralLimit) {
            darkChannels[0].push_back(s.r); darkChannels[1].push_back(s.g); darkChannels[2].push_back(s.b);
        }
        if(s.luma>=lightLimit && spread<=lightNeutralLimit) {
            lightChannels[0].push_back(s.r); lightChannels[1].push_back(s.g); lightChannels[2].push_back(s.b);
        }
    }
    if(darkChannels[0].size()<20 || lightChannels[0].size()<20) {
        result.message=Tr(L"No pude separar de forma fiable barras negras y fondo blanco neutros");
        return result;
    }

    for(int c=0;c<3;++c) {
        result.correction.black[c]=float(Median(darkChannels[c]));
        result.correction.white[c]=float(Median(lightChannels[c]));
        if(result.correction.white[c]-result.correction.black[c]<45.0f) {
            result.message=Tr(L"La referencia blanco/negro del código no es consistente entre canales");
            return result;
        }
    }

    const float blackMin=*std::min_element(result.correction.black.begin(),result.correction.black.end());
    const float blackMax=*std::max_element(result.correction.black.begin(),result.correction.black.end());
    const float whiteMin=*std::min_element(result.correction.white.begin(),result.correction.white.end());
    const float whiteMax=*std::max_element(result.correction.white.begin(),result.correction.white.end());
    if(blackMax-blackMin>28.0f) {
        result.message=Tr(L"La referencia negra del código no es lo bastante neutra para una corrección segura");
        return result;
    }
    if(whiteMax-whiteMin>22.0f) {
        result.message=Tr(L"La referencia blanca del código no es lo bastante neutra para una corrección segura");
        return result;
    }

    const float contrast=0.2126f*(result.correction.white[0]-result.correction.black[0])+
                         0.7152f*(result.correction.white[1]-result.correction.black[1])+
                         0.0722f*(result.correction.white[2]-result.correction.black[2]);
    const float contrastConfidence=std::clamp((contrast-70.0f)/130.0f,0.0f,1.0f);
    result.correction.confidence=0.60f*detectorConfidence+0.40f*contrastConfidence;
    if(result.correction.confidence<0.45f) {
        result.message=Tr(L"Detecté un posible código, pero la confianza es demasiado baja para corregirlo");
        return result;
    }

    result.success=true;
    const int percent=int(std::lround(result.correction.confidence*100.0f));
    result.message=std::wstring(Tr(L"Corrección calculada desde el código de barras (confianza "))+std::to_wstring(percent)+L"%)";
    return result;
}

std::unique_ptr<Gdiplus::Bitmap> CorrectBackBitmap(Gdiplus::Bitmap& source,const BackColorCorrection& correction) {
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) return {};
    const int width=static_cast<int>(source.GetWidth()),height=static_cast<int>(source.GetHeight());
    auto corrected=std::make_unique<Gdiplus::Bitmap>(width,height,PixelFormat32bppARGB);
    if(corrected->GetLastStatus()!=Gdiplus::Ok) return {};
    {
        Gdiplus::Graphics g(corrected.get());
        g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        g.DrawImage(&source,Gdiplus::Rect(0,0,width,height),0,0,width,height,Gdiplus::UnitPixel);
    }

    Gdiplus::Rect rect(0,0,width,height);
    Gdiplus::BitmapData data{};
    if(corrected->LockBits(&rect,Gdiplus::ImageLockModeRead|Gdiplus::ImageLockModeWrite,PixelFormat32bppARGB,&data)!=Gdiplus::Ok)
        return {};

    constexpr float targetBlack=6.0f;
    constexpr float targetWhite=249.0f;
    constexpr float toneStrength=0.84f;
    constexpr float wbStrength=0.45f;
    const float blackLuma=0.2126f*correction.black[0]+0.7152f*correction.black[1]+0.0722f*correction.black[2];
    const float whiteLuma=0.2126f*correction.white[0]+0.7152f*correction.white[1]+0.0722f*correction.white[2];
    const float lumaSpan=std::max(55.0f,whiteLuma-blackLuma);
    const float avgWhite=(correction.white[0]+correction.white[1]+correction.white[2])/3.0f;
    std::array<float,3> whiteBalanceGain{};
    for(int c=0;c<3;++c) {
        const float gain=avgWhite/std::max(1.0f,correction.white[c]);
        whiteBalanceGain[c]=std::clamp(1.0f+(gain-1.0f)*wbStrength,0.90f,1.10f);
    }
    const auto mapChannel=[&](float value,int c) {
        const float mappedTone=targetBlack+(value-blackLuma)*(targetWhite-targetBlack)/lumaSpan;
        const float balanced=mappedTone*whiteBalanceGain[c];
        return std::clamp(value+(balanced-value)*toneStrength,0.0f,255.0f);
    };
    auto* scan=static_cast<uint8_t*>(data.Scan0);
    const int stride=data.Stride;
    for(int y=0;y<height;++y) {
        uint8_t* row=stride>=0 ? scan+size_t(y)*size_t(stride)
                               : scan+size_t(height-1-y)*size_t(-stride);
        for(int x=0;x<width;++x) {
            uint8_t* p=row+x*4;
            p[2]=static_cast<uint8_t>(std::lround(mapChannel(p[2],0)));
            p[1]=static_cast<uint8_t>(std::lround(mapChannel(p[1],1)));
            p[0]=static_cast<uint8_t>(std::lround(mapChannel(p[0],2)));
        }
    }
    corrected->UnlockBits(&data);
    return corrected;
}

} // namespace miau
