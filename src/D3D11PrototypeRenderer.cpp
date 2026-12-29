#include "D3D11PrototypeRenderer.h"
#include "BackColorCorrection.h"
#include "TrayFallbackColor.h"
#include "TrackInfoReader.h"
#include "JewelCaseGeometry.h"
#include "../resources/resource.h"
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <cstring>
#include <cstdint>
#include <algorithm>
#include <iterator>
#include <cmath>
#include <cfloat>
#include <chrono>

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace miau {
namespace {
constexpr char kShader[] = R"HLSL(
cbuffer Scene : register(b0) {
    row_major float4x4 mvp;
    row_major float4x4 model;
    float4 lightDir;
    float4 cameraPos;
    float4 tint;
    float4 params; // x=material, y=alpha, z=texture slot, w=scene opacity
    float4 details; // xy=disc centre in model space, z=previous artwork weight, w=case surface
float4 finish; // x=plastic presence, y=case reflections, z=point light, w=reflection enabled
    float4 trayBounds; // min x/y, max x/y
    float4 backFinish; // x=film, y=rear reflections, z=disc centre depth, w=light time
};
Texture2D tex0 : register(t0);
Texture2D previousArtwork : register(t1);
SamplerState samp0 : register(s0);
struct VSIn {
    float3 pos:POSITION;
    float3 normal:NORMAL;
    float2 uv:TEXCOORD0;
    float4 color:COLOR0;
};
struct VSOut {
    float4 pos:SV_POSITION;
    float3 normal:NORMAL;
    float3 world:TEXCOORD0;
    float2 uv:TEXCOORD1;
    float3 local:TEXCOORD2;
    float4 color:COLOR0;
};
VSOut VSMain(VSIn v) {
    VSOut o;
    o.pos=mul(float4(v.pos,1),mvp);
    o.normal=normalize(mul(float4(v.normal,0),model).xyz);
    o.world=mul(float4(v.pos,1),model).xyz;
    o.uv=v.uv;
    o.local=v.pos;
    o.color=v.color;
    return o;
}
float3 SlotColor(float slot) {
    if(slot > 3.5) return float3(0.09,0.10,0.11); // tray base
    if(slot > 2.5) return float3(0.80,0.82,0.86); // disc/chrome
    if(slot > 1.5) return float3(0.40,0.24,0.22); // back insert
    if(slot > 0.5) return float3(0.26,0.50,0.70); // front/booklet
    return float3(0.12,0.13,0.15);               // solid fallback
}
float3 PointLightResponse(float3 normal,float3 view,float3 world) {
    float3 toLight=(details.w>0.5 ? float3(1.55,0.62,-0.55) : float3(-0.38,0.62,-1.30))-world;
    float distance2=max(dot(toLight,toLight),0.001);
    float3 light=toLight*rsqrt(distance2);
    float attenuation=1.0/(1.0+0.35*distance2);
    float3 halfVector=normalize(light+view);
    float highlight=saturate(dot(normal,halfVector));
    return float3(saturate(dot(normal,light))*attenuation,
                  pow(highlight,42.0)*attenuation,
                  pow(highlight,65.0)*attenuation);
}
// Two broad studio panels approximate a prefiltered environment reflection.
// They move over the real mesh as the case turns, with no extra texture upload.
float3 StudioReflection(float3 normal,float3 view,float roughness) {
    float3 reflected=reflect(-view,normal);
    float width=lerp(42.0,5.0,saturate(roughness));
    float strip=pow(saturate(dot(reflected,normalize(details.w>0.5 ? float3(0.94,0.18,-0.30) : float3(-0.17,0.13,-0.977)))),width);
    float fillStrip=pow(saturate(dot(reflected,normalize(details.w>0.5 ? float3(0.84,-0.12,-0.52) : float3(0.53,-0.19,-0.83)))),width*0.70);
    float fresnel=pow(1.0-saturate(dot(normal,view)),5.0);
    return float3(0.90,0.94,1.0)*strip*(0.30+0.70*fresnel)+
           float3(0.55,0.68,0.82)*fillStrip*(0.18+0.55*fresnel);
}
// Finite softbox reflected across the surface, including position as well as
// orientation. A flat printed disc therefore has a localized highlight.
float SoftboxReflection(float3 normal,float3 view,float3 world,float roughness) {
    float3 ray=reflect(-view,normal);
    float t=(-1.50-world.z)/min(ray.z,-0.001);
    float2 hit=world.xy+ray.xy*t-(details.w>0.5 ? float2(2.0,0.48) : float2(-0.26,0.18));
    float2 extent=float2(0.16,0.72)+roughness*float2(0.26,0.18);
    float2 q=hit/extent;
    // A rounded rectangle, softened by the material roughness.
    float2 q2=q*q;
    return exp2(-2.0*dot(q2,q2))*step(ray.z,-0.001)*step(0.0,t);
}
// Slanted window reflection for the clear lid: one wide and one thin feathered band
// that sweep across the case as it turns.
float LidStreak(float3 normal,float3 view,float3 world) {
    float3 ray=reflect(-view,normal);
    float t=(-1.50-world.z)/min(ray.z,-0.001);
    float2 hit=world.xy+ray.xy*t;
    float s=hit.x+0.42*hit.y+0.10;
    float wideX=(s+0.14)/0.21,thinX=(s-0.17)/0.055;
    float wide=exp2(-3.0*wideX*wideX),thin=exp2(-3.0*thinX*thinX);
    return (wide+0.40*thin)*step(ray.z,-0.001)*step(0.0,t);
}
// A CD's circular tracks act as a diffraction grating. The tangent alignment
// confines each spectral highlight to two opposing, widening radial wedges.
float3 DiscSpectrum(float wavelength) {
    float x=saturate((wavelength-400.0)/300.0);
    float3 a=float3(3.54585,2.93225,2.41594);
    float3 b=float3(0.69549,0.49228,0.27699);
    float3 c=float3(0.02313,0.15225,0.52608);
    float3 d=float3(3.90307,3.21183,3.96587);
    float3 e=float3(0.11749,0.86755,0.66078);
    float3 f=float3(0.84897,0.88445,0.73949);
    float3 first=saturate(1.0-(a*(x-b))*(a*(x-b))-c);
    float3 second=saturate(1.0-(d*(x-e))*(d*(x-e))-f);
    return (first+second)*step(380.0,wavelength)*step(wavelength,760.0);
}
float3 DiscGrating(float3 light,float3 view,float3 radial,float3 tangent,float spread) {
    if(details.w<0.0) return float3(0,0,0);
    float3 halfway=light+view;
    float along=dot(halfway,tangent);
    float across=abs(dot(halfway,radial));
    float wedge=exp(-along*along/(spread*spread));
    return (DiscSpectrum(1600.0*across)+
            0.75*DiscSpectrum(800.0*across)+
            0.45*DiscSpectrum(533.3*across))*wedge;
}
float DiscInkSheen(float3 light,float3 view,float3 tangent,float spread) {
    float along=dot(light+view,tangent);
    return exp(-along*along/(spread*spread));
}
float3 RotateDiscLight(float3 light,float3 axis,float angle) {
    float s=sin(angle),c=cos(angle);
    return light*c+cross(axis,light)*s+axis*dot(axis,light)*(1.0-c);
}
float DiscLightGate(float time,float period,float seed,float threshold) {
    float cycle=floor(time/period);
    float phase=frac(time/period);
    float current=step(threshold,frac(sin((cycle+seed)*12.9898)*43758.5453));
    float next=step(threshold,frac(sin((cycle+seed+1.0)*12.9898)*43758.5453));
    // Only interpolate at a state change; consecutive lit cycles stay lit.
    return lerp(current,next,smoothstep(0.72,1.0,phase));
}
float Hash21(float2 p) { return frac(sin(dot(p,float2(127.1,311.7)))*43758.5453); }
float ValueNoise(float2 p) {
    float2 c=floor(p),f=frac(p);
    f=f*f*(3.0-2.0*f);
    return lerp(lerp(Hash21(c),Hash21(c+float2(1,0)),f.x),
                lerp(Hash21(c+float2(0,1)),Hash21(c+float2(1,1)),f.x),f.y);
}
// Derivative bump mapping: perturbs N by a scalar height field without tangents.
float3 BumpNormal(float3 N,float3 world,float height) {
    float3 dpdx=ddx(world),dpdy=ddy(world);
    float3 r1=cross(dpdy,N),r2=cross(N,dpdx);
    float det=dot(dpdx,r1);
    float3 grad=sign(det)*(ddx(height)*r1+ddy(height)*r2);
    float3 bent=abs(det)*N-grad;
    // Degenerate (sliver) triangles give a zero vector: keep the plain normal, never NaN.
    float len2=dot(bent,bent);
    return (len2>1e-24 && len2==len2) ? bent*rsqrt(len2) : N;
}
// Fullscreen triangle: blend a constant background over the completed scene.
// No capture, intermediate texture, or CPU alpha blend is required.
float4 FadeVS(uint id:SV_VertexID):SV_POSITION {
    return float4(id==2 ? 3.0 : -1.0, id==1 ? 3.0 : -1.0, 0.0, 1.0);
}
float4 FadePS():SV_TARGET { return float4(0.035,0.042,0.055,1.0-saturate(params.w)); }
// Backdrop: a faint pool of the album's own colour behind the case.
// tint=colour, trayBounds=xy centre, z radius (pixels).
float4 BackdropPS(float4 pos:SV_POSITION):SV_TARGET {
    float2 q=(pos.xy-trayBounds.xy)/trayBounds.z;
    float3 color=float3(0.035,0.042,0.055)+tint.rgb*0.19*exp(-1.6*dot(q,q));
    color+=(frac(sin(dot(pos.xy,float2(12.9898,78.233)))*43758.5453)-0.5)/255.0;
    return float4(color,1.0);
}
float4 PSMain(VSOut i):SV_TARGET {
    float3 geometricN=normalize(i.normal);
    float3 V=normalize(cameraPos.xyz-i.world);
    float signedFacing=dot(geometricN,V);
    float3 N=signedFacing<0.0 ? -geometricN : geometricN;
    // The Blender tray well contains radial triangles with uneven vertex normals.
    // Keep its broad molded surface close to one plane, retaining the steep
    // sidewalls so the hub and circular recess still catch light.
    if(params.x>1.1 && params.x<1.5) {
        float3 planeN=normalize(mul(float4(0,0,1,0),model).xyz);
        if(dot(planeN,V)<0.0) planeN=-planeN;
        float planar=smoothstep(0.35,0.85,abs(dot(N,planeN)));
        N=normalize(lerp(N,planeN,planar*0.82));
    }
    float3 L=normalize(-lightDir.xyz);                         // key light
    float3 fillL=normalize(float3(0.58,0.28,0.77));           // soft fill
    float3 H=normalize(L+V);
    float ndl=saturate(dot(N,L));
    float fill=saturate(dot(N,fillL));
    float hemi=saturate(N.y*0.5+0.5);                         // broad ambient lift from above
    float material=params.x;
    float alpha=params.y;
    float texSlot=params.z;
    float sceneOpacity=saturate(params.w);
    float plasticPresence=saturate(finish.x);
    float reflectionEnabled=saturate(finish.w);
    float reflectionGain=saturate(finish.y)*1.8*reflectionEnabled;
    float caseLightGain=saturate(finish.z)*1.6;
    float3 sceneClear=float3(0.035,0.042,0.055);
    float4 texel = (texSlot > 0.5) ? tex0.Sample(samp0, i.uv) : float4(SlotColor(texSlot),1.0);
    if(details.z>0.0) texel=lerp(texel,previousArtwork.Sample(samp0,i.uv),details.z);
    float3 base=texel.rgb*tint.rgb*i.color.rgb;
    float rim=pow(1.0-saturate(dot(N,V)),1.65);

    // The mesh's printed-plane normals point inward in the closed front pose.
    // Keep the front on that side and the booklet on the opposite side, so the
    // booklet cannot appear mirrored through a closed cover.
    if(texSlot>0.5 && texSlot<1.5) clip(-signedFacing-0.002);
    if(texSlot>4.5 && texSlot<5.5) clip(signedFacing-0.002);

    // Clear shell and molded tray plastic.
    if(material > 0.5 && material < 1.5) {
        float3 pointResponse=PointLightResponse(N,V,i.world);
        float pointSpec=pointResponse.y;
        float3 pointDirection=normalize((details.w>0.5 ? float3(1.55,0.62,-0.55) : float3(-0.38,0.62,-1.30))-i.world);
        float broadPoint=pow(saturate(dot(N,normalize(pointDirection+V))),11.0);
        float sharp=pow(saturate(dot(N,H)),96.0);
        float broad=pow(saturate(dot(N,H)),18.0);
        float edge=saturate(rim*1.35);
        if(material>=1.1) {
            // Corners, well and hinge use the same plastic; their normals shape the highlights.
            float grazing=pow(1.0-saturate(abs(dot(N,V))),3.0);
            float transmission=plasticPresence*(0.045+0.15*grazing);
            float glint=reflectionGain*(0.055*sharp+0.075*caseLightGain*pointSpec+
                0.045*StudioReflection(N,V,0.14).r)*(0.30+0.95*grazing);
            float coverage=saturate(transmission+glint);
            float3 composite=(float3(0.74,0.76,0.78)*transmission+float3(0.96,0.98,1.0)*glint)/max(coverage,0.001);
            return float4(saturate(composite),coverage*sceneOpacity);
        }
        // The rear inlay is dark enough that the shell's broad edge tint reads
        // as faded paper. Mark only that clear shell from the draw call below.
        float rearShell=(1.0-step(0.5,tint.a));
        float3 shellPlaneN=normalize(mul(float4(0,0,1,0),model).xyz);
        if(dot(shellPlaneN,V)<0.0) shellPlaneN=-shellPlaneN;
        float shellFace=smoothstep(0.88,0.975,abs(dot(N,shellPlaneN)));
        float shellWall=(1.0-shellFace);
        float panelEdgeDistance=min(min(i.uv.x,1.0-i.uv.x),min(i.uv.y,1.0-i.uv.y));
        float partWidth=max(trayBounds.z-trayBounds.x,0.001);
        float partHeight=max(trayBounds.w-trayBounds.y,0.001);
        float minPartDim=max(min(partWidth,partHeight),0.001);
        float localEdgeDistance=min(min(i.local.x-trayBounds.x,trayBounds.z-i.local.x),
                                    min(i.local.y-trayBounds.y,trayBounds.w-i.local.y));
        float localEdgeNorm=saturate(localEdgeDistance/(0.5*minPartDim));
        float shellCenter=shellFace*smoothstep(0.10,0.44,localEdgeNorm);
        float shellOuterEdge=shellWall*(1.0-smoothstep(0.035,0.18,localEdgeNorm));
        float shellLateral=shellWall*smoothstep(0.18,0.72,edge)*(0.30+0.70*(1.0-shellCenter));
        float3 studio=StudioReflection(N,V,0.22);
        float panel=SoftboxReflection(N,V,i.world,0.12);
        float caseHeight=max(trayBounds.w-trayBounds.y,0.001);
        float caseY=saturate((i.local.y-trayBounds.y)/caseHeight);
        float upperReflection=smoothstep(0.40,0.76,caseY);
        float topCatch=exp2(-30.0*(caseY-0.82)*(caseY-0.82));
        float shellReflectionTaming=lerp(1.0,0.88,shellCenter);
        float3 reflected=reflectionGain*shellReflectionTaming*(float3(1.0,1.0,1.0)*
            ((0.15*sharp+0.035*broad+caseLightGain*(0.14*pointSpec+0.09*broadPoint)+0.16*panel)*upperReflection+
             0.07*topCatch*broadPoint)+
            studio*(0.07+0.12*upperReflection+0.18*edge));
        float shellFaceReflection=reflectionEnabled*shellFace*
            (0.018+0.050*reflectionGain)*
            (0.20*broad+0.38*panel+0.14*sharp+caseLightGain*(0.06*pointSpec+0.05*broadPoint));
        reflected+=float3(0.96,0.98,1.0)*shellFaceReflection;
        // Face-on reflections lift dark cover art. Keep their full strength at grazing angles.
        float faceOn=shellFace*smoothstep(0.62,0.96,abs(dot(N,V)));
        reflected*=lerp(1.0,0.16,faceOn);
        // Fades toward the bottom of the lid, like a window reflected from above.
        reflected+=float3(0.95,0.98,1.0)*reflectionGain*shellFace*LidStreak(N,V,i.world)*
            lerp(0.006,0.038,caseY)*(1.0+2.0*rim);
        // Clear front/back shell edges should be seen through bright dielectric
        // reflections, not by laying a grey translucent film over the artwork.
        // This keeps white scans white right up to the edge while preserving the
        // case silhouette on darker covers.
        float shellEdgeReflection=reflectionEnabled*
            (0.070*shellOuterEdge+0.060*shellLateral+0.030*edge+0.16*edge*edge*edge)*
            (0.55+0.45*reflectionGain);
        reflected+=float3(0.82,0.89,0.96)*shellEdgeReflection;
        float3 plastic=float3(0.52,0.60,0.69)*(0.45+0.30*edge) +
                       float3(0.18,0.25,0.32)*(0.08*fill+0.10*caseLightGain*pointResponse.x);
        float3 broadLift=float3(0.15,0.18,0.22)*(0.08+0.12*hemi);
        float3 shellFaceFilmColor=float3(0.968,0.976,0.988);
        plastic+=broadLift;
        plastic+=float3(0.18,0.22,0.28)*(0.24*shellOuterEdge+0.11*edge+0.12*shellLateral);
        // Let the center of the front/back case panels read closer to bare clear
        // polycarbonate so the printed cover/back colours remain vivid. The edges
        // stay more visible to preserve the silhouette of the jewel case.
        plastic=lerp(plastic,plastic*0.34,shellCenter);
        // The flat front/back plane still needs a tiny neutral transmission so
        // the artwork reads as being behind plastic, but without the old grey
        // vignette. Keep it colourless and uniform across the face.
        plastic=lerp(plastic,shellFaceFilmColor,shellFace*0.96);
        float plasticAlpha=alpha*saturate(0.16+0.86*plasticPresence+
            0.56*edge+reflectionGain*((0.23*sharp+0.16*studio.r+
                caseLightGain*(0.16*pointSpec+0.12*broadPoint))*upperReflection+0.07*topCatch));
        // Front/back shell has no coloured/translucent edge film. Its visibility
        // now comes from the reflection term above. Keep only a tiny amount on
        // true grazing sidewalls so physical thickness does not vanish entirely.
        plasticAlpha*=shellWall;
        plasticAlpha+=plasticPresence*(0.006+0.004*shellFace);
        plasticAlpha+=plasticPresence*(0.010*shellLateral);
        if(rearShell>0.5) {
            // Transmit the back scan unchanged across its entire flat surface.
            // The old shellOuterEdge mask reaches 18% of the half-width and
            // illuminates bevels over the printed panel as a lavender band.
            // Restrict the frame glint to the physical rim; reflections on the
            // flat face are allowed only after a short clear margin.
            float rearFaceInterior=smoothstep(0.04,0.12,localEdgeNorm);
            float rearRim=shellWall*(1.0-smoothstep(0.005,0.025,localEdgeNorm));
            // The inlay is physically behind the shell, but an almost zero-alpha
            // wall makes its outer edge look detached. Give only the actual thin
            // polycarbonate sidewall a neutral body; do not tint the printed face.
            plastic=lerp(plastic,float3(0.48,0.50,0.52),rearRim);
            plasticAlpha=plasticPresence*(0.008*backFinish.x*shellFace+0.16*rearRim);
            float faceGlint=shellFace*rearFaceInterior*upperReflection*reflectionGain*
                (0.06*sharp+0.06*LidStreak(N,V,i.world)+caseLightGain*(0.04*pointSpec+0.03*broadPoint));
            float edgeGlint=rearRim*reflectionGain*0.035*sharp;
            reflected=float3(0.97,0.98,1.0)*(faceGlint+edgeGlint)*backFinish.y;
        }
        plasticAlpha=min(plasticAlpha,0.26);
        // Surface reflection is not multiplied by the shell's transmission again.
        float coverage=saturate(plasticAlpha+max(reflected.r,max(reflected.g,reflected.b)));
        float3 composite=(plastic*plasticAlpha+reflected)/max(coverage,0.001);
        return float4(saturate(composite),coverage*sceneOpacity);
    }

    // Transparent tray-art composite path retained for compatibility.
    if(material > 2.5 && material < 3.5) {
        float spec=pow(saturate(dot(N,H)),28.0);
        float coverage=saturate(texel.a);
        float panelEdgeDistance=min(min(i.uv.x,1.0-i.uv.x),min(i.uv.y,1.0-i.uv.y));
        float outerEdge=1.0-smoothstep(0.020,0.085,panelEdgeDistance);
        float discDistance=length(i.uv-float2(0.5,0.5));
        float clearWell=1.0-smoothstep(0.16,0.29,discDistance);
        float outerFrame=smoothstep(0.30,0.48,discDistance);
        float hub=1.0-smoothstep(0.02,0.08,discDistance);
        float wellRing=smoothstep(0.23,0.28,discDistance)*(1.0-smoothstep(0.32,0.37,discDistance));
        float hubRing=smoothstep(0.06,0.085,discDistance)*(1.0-smoothstep(0.10,0.125,discDistance));
        float structural=max(outerEdge,max(wellRing,hubRing));
        float frosted=saturate(0.08+0.92*outerFrame);
        float3 clearBase=lerp(float3(0.06,0.08,0.10),float3(0.10,0.12,0.14),frosted);
        float3 trayBase=lerp(clearBase,base,coverage);
        float3 tray=trayBase*(0.93+0.05*ndl+0.02*fill)*(1.0-0.05*outerFrame)+
            float3(1,1,1)*spec*(0.12+0.08*outerFrame+0.06*hub+0.12*structural)+
            float3(0.16,0.22,0.30)*rim*(0.05+0.08*outerFrame+0.03*hub+0.14*structural)+
            float3(0.14,0.18,0.22)*(0.10*structural);
        float trayAlpha=lerp(0.10+0.12*clearWell+0.16*outerFrame+0.10*hub+0.16*structural,1.0,coverage);
        return float4(lerp(sceneClear,saturate(tray),sceneOpacity),trayAlpha);
    }

    // Fallback tray: opaque black polystyrene with the stippled, slightly
    // pebbly ("grumoso") finish of real jewel-case trays. Grain is a height field
    // in mesh space that bends the normal, so highlights break into fine sparkle.
    // It fades out when the grain is smaller than a pixel to avoid shimmer.
    if(material > 3.5 && material < 4.5) {
        float2 p=i.local.xy+i.local.z*float2(0.71,1.37);
        // Slightly coarser than the real ~0.3 mm stipple so it still reads at
        // window sizes; the finer octave joins in when the case is large on screen.
        // Injection-moulded polystyrene: satin black with a very fine micro-texture
        // (not a coarse pebble, which read as leather).
        float2 grainUv=p*420.0;
        float grainVisibility=1.0-smoothstep(0.7,1.8,length(fwidth(grainUv)));
        float fineVisibility=1.0-smoothstep(0.7,1.8,length(fwidth(grainUv*2.6)));
        float height=(0.70*ValueNoise(grainUv)*grainVisibility+0.30*ValueNoise(grainUv*2.6+17.0)*fineVisibility);
        // Hinge bar (tint.a 0.5): ribs running along the bar, ~0.8 mm pitch, only on its
        // front face (mesh z = -0.052, flush with the lid); ramps and side wall stay plain.
        float ribPhase=i.local.x*785.0;
        float ribs=(tint.a<0.9 ? 1.0 : 0.0)*(1.0-smoothstep(-0.0508,-0.0495,i.local.z))*
                   (1.0-smoothstep(0.12,0.28,fwidth(ribPhase)/6.2832)); // fade before Nyquist: no moire
        height=lerp(height,0.5+2.0*sin(ribPhase),ribs*0.85);
        float trayDiscDistance=length(i.local.xy-details.xy);
        float panelEdgeDistance=min(min(i.uv.x,1.0-i.uv.x),min(i.uv.y,1.0-i.uv.y));
        float outerEdge=1.0-smoothstep(0.020,0.085,panelEdgeDistance);
        float wellRing=smoothstep(0.515,0.545,trayDiscDistance)*(1.0-smoothstep(0.585,0.615,trayDiscDistance));
        float hubRing=smoothstep(0.080,0.100,trayDiscDistance)*(1.0-smoothstep(0.132,0.155,trayDiscDistance));
        float structural=max(outerEdge,max(wellRing,hubRing));
        // Moulded rims and the hub teeth are smoother than the broad stippled faces.
        float3 Nb=BumpNormal(N,i.world,height*0.0011*(1.0-0.7*structural));
        float3 Hb=normalize(L+V);
        float3 trayColor=max(tint.rgb,float3(0.012,0.012,0.013));
        float3 pointResponse=PointLightResponse(Nb,V,i.world);
        float diffuse=0.62+0.22*saturate(dot(Nb,L))+0.10*saturate(dot(Nb,fillL))+0.06*hemi+
                      0.06*caseLightGain*pointResponse.x;
        float fresnel=pow(1.0-saturate(dot(Nb,V)),4.0);
        float sparkle=pow(saturate(dot(Nb,Hb)),60.0)*0.16+pow(saturate(dot(Nb,Hb)),12.0)*0.035;
        float3 studio=StudioReflection(Nb,V,lerp(0.55,0.25,structural));
        float3 sheen=float3(0.86,0.90,0.96)*(sparkle+caseLightGain*0.12*pointResponse.y)+
                     studio*(0.05+0.12*fresnel+0.10*structural);
        // Black plastic shows its texture through a satin sheen, not its albedo:
        // each stipple catches a little room light, brighter toward grazing angles.
        float satin=(0.030+0.110*fresnel+0.040*saturate(dot(Nb,fillL)))*(0.85+0.30*height);
        // Moulded relief (well, ribs, rims) reads through light on its slopes, added
        // as grey rather than multiplied by the near-black pigment.
        float facing=saturate(dot(N,V));
        float relief=0.030*saturate(dot(N,L))+0.026*saturate(dot(N,fillL))+0.055*pow(1.0-facing,2.0)+
                     0.020*(1.0-smoothstep(0.92,0.995,facing));
        // Rib crests catch a thin grey line of light; grooves stay black.
        relief+=ribs*0.10*smoothstep(0.2,0.9,0.5+0.5*sin(ribPhase))*(0.6+0.4*saturate(dot(N,fillL)));
        float3 tray=trayColor*diffuse+float3(0.80,0.84,0.90)*(satin+relief)+trayColor*0.10*structural+sheen*reflectionEnabled;
        return float4(lerp(sceneClear,saturate(tray),sceneOpacity),1.0);
    }

    // CD: infer exposed aluminium from neutral midtones in opaque label scans.
    // Diffraction belongs to that metal only; coloured ink retains its artwork.
    if(material > 1.5) {
        // The Blender CD has an entire radial sector with bad vertex normals.
        // Derive each triangle's true surface normal from its 3D position so no
        // interpolated normal can draw a spoke across the printed label.
        float3 discN=normalize(cross(ddx(i.world),ddy(i.world)));
        discN=dot(discN,V)<0.0 ? -discN : discN;
        float discRim=pow(1.0-saturate(dot(discN,V)),1.65);
        float3 pointLight=PointLightResponse(discN,V,i.world);
        float2 d=i.uv-float2(0.5,0.5);
        float r=length(d);
        float high=max(texel.r,max(texel.g,texel.b));
        float low=min(texel.r,min(texel.g,texel.b));
        float luminance=dot(texel.rgb,float3(0.2126,0.7152,0.0722));
        // Treat near-neutral tones as exposed aluminium. Coloured paper and
        // ink, including warm cream scans, keep their source colour instead
        // of being replaced by a uniform silver material.
        float neutral=1.0-smoothstep(0.08,0.26,high-low);
        float midtone=smoothstep(0.11,0.43,luminance)*
                      (1.0-0.65*smoothstep(0.90,0.99,luminance));
        float exposedMetal=neutral*midtone*step(0.67,texel.a);
        // Antialiased dark print contains neutral grey edge pixels. Preserve
        // those pixels where luminance changes sharply across the screen,
        // instead of replacing their partial ink coverage with bright metal.
        // Derivatives reuse the sampled texel and need no neighbouring reads.
        float printEdge=max(abs(ddx(luminance)),abs(ddy(luminance)));
        float edgeInk=smoothstep(0.10,0.30,printEdge)*
                      (1.0-smoothstep(0.72,0.92,luminance));
        exposedMetal*=1.0-0.88*edgeInk;
        float innerRing=smoothstep(0.135,0.153,r)*(1.0-smoothstep(0.165,0.183,r));
        float innerMetal=innerRing*neutral*saturate((luminance-0.25)/0.35);
        float outerRing=smoothstep(0.464,0.481,r)*(1.0-smoothstep(0.491,0.498,r));
        exposedMetal=max(exposedMetal,max(innerMetal,outerRing));
        float3 ink=base*(0.97+0.040*saturate(dot(discN,L))+
                         0.025*saturate(dot(discN,fillL)));
        // The radial direction follows the rotating disc mesh. Light and view
        // stay in world space, so the two spectral wedges move over the print.
        float2 radialSeed=d+float2(0.000001,0.0);
        float2 radial2=radialSeed*rsqrt(max(dot(radialSeed,radialSeed),0.000000000001));
        float3 radial=normalize(mul(float4(radial2,0.0,0.0),model).xyz);
        float3 tangent=normalize(mul(float4(-radial2.y,radial2.x,0.0,0.0),model).xyz);
        // Use the view at the disc centre for both axes. A per-pixel view bent
        // the two halves of a wedge apart, especially on large tilted discs.
        float3 discCentre=mul(float4(details.xy,backFinish.z,1.0),model).xyz;
        float3 centreView=normalize(cameraPos.xyz-discCentre);
        float lightTime=backFinish.w;
        float3 planeNormal=normalize(mul(float4(0.0,0.0,1.0,0.0),model).xyz);
        float primaryAngle=0.065*lightTime+0.08*sin(lightTime*0.21);
        float3 primaryLight=RotateDiscLight(
            normalize(float3(-0.55,0.22,-0.81)),planeNormal,primaryAngle);
        // Keep one existing diffraction axis faintly present on the player;
        // the second axis can still disappear. Neither starts while docked.
        float startFade=smoothstep(0.0,0.55,lightTime);
        float primaryGain=startFade*lerp(0.30,1.0,
            DiscLightGate(lightTime+2.3,11.6,0.78,0.40));
        float secondaryGain=startFade*DiscLightGate(lightTime+0.7,8.2,8.19,0.35);
        float3 holo=float3(0.0,0.0,0.0);
        float inkSheen=0.0;
        // Only the primary light makes a broad satin band on printed ink.
        // The secondary light contributes its narrower clearcoat glint.
        float satinSheen=0.0;
        if(primaryGain>0.001) {
            holo+=primaryGain*1.18*
                DiscGrating(primaryLight,centreView,radial,tangent,0.10);
            // Ink reflects a broader neutral studio light even where no
            // wavelength satisfies the diffraction grating.
            inkSheen+=primaryGain*0.18*
                DiscInkSheen(primaryLight,centreView,tangent,0.20);
            satinSheen+=max(primaryGain,0.70*startFade)*0.27*
                DiscInkSheen(primaryLight,centreView,tangent,0.37);
        }
        if(secondaryGain>0.001) {
            float3 secondaryBase=normalize(float3(0.52,0.46,-0.72));
            float secondaryAngle=-0.10*lightTime+0.07*sin(lightTime*0.33);
            float3 secondaryLight=RotateDiscLight(
                secondaryBase,planeNormal,secondaryAngle);
            holo+=secondaryGain*0.48*
                DiscGrating(secondaryLight,centreView,radial,tangent,0.13);
            inkSheen+=secondaryGain*0.10*
                DiscInkSheen(secondaryLight,centreView,tangent,0.23);
        }
        // Suppress diffraction at the transparent centre and at the clear lip.
        // Reflective coating reaches almost 118 mm diameter on a 120 mm disc.
        // Keep the last narrow radial millimetre for clear polycarbonate.
        float dataBand=smoothstep(0.180,0.225,r)*(1.0-smoothstep(0.490,0.496,r));
        // Ink may continue across the clamping ring. Let the scan's alpha,
        // rather than the metal coating's fixed inner radius, govern its sheen.
        float inkReflectionBand=smoothstep(0.108,0.122,r)*
                                (1.0-smoothstep(0.490,0.496,r))*texel.a;
        float wedgeIntensity=saturate(max(holo.r,max(holo.g,holo.b)));
        float3 inkBase=ink;
        // Ink reflects the same moving axes as aluminium, but its broad satin
        // response raises the source colour itself. Very dark print needs a
        // restrained neutral varnish reflection: multiplying black alone
        // cannot reveal the moving band.
        float broadAxis=saturate(satinSheen/0.24)*
                        inkReflectionBand*reflectionEnabled;
        float broadSatin=0.48*broadAxis;
        float darkInk=1.0-smoothstep(0.04,0.32,luminance);
        float darkVarnish=0.13*darkInk*broadAxis;
        float clearcoat=0.037*
            (1.0-0.35*sqrt(saturate(luminance)))*
            saturate(inkSheen/0.18)*inkReflectionBand*reflectionEnabled;
        ink=saturate(inkBase*(1.0+broadSatin)+darkVarnish+clearcoat);
        // Brighten the sampled colour where aluminium is inferred rather
        // than substituting a flat silver swatch. This retains the source's
        // subtle hue, gradients and antialiased detail beneath the glints.
        float metalLight=reflectionEnabled*saturate(
            0.60*wedgeIntensity+0.40*inkSheen/0.18);
        float metalLift=0.10+0.34*(1.0-saturate(luminance));
        // Bare metal sits darker away from the light axis so the turning glint stands out.
        float3 metallic=(inkBase+(1.0-inkBase)*metalLift)*(0.80+0.20*metalLight)+
                        float3(0.14,0.16,0.18)*metalLight+
                        reflectionEnabled*holo*dataBand*0.55;
        // The outer annulus is polished silver on every disc, regardless of
        // the artwork's colour or alpha. Both moving light axes can reflect
        // strongly here; a narrow white core gives the edge a metallic flash.
        float rimBand=smoothstep(0.472,0.482,r)*
                      (1.0-smoothstep(0.491,0.497,r));
        float rimCore=exp2(-1.5*pow((r-0.487)/0.0035,2.0));
        float rimLight=reflectionEnabled*saturate(
            0.65*inkSheen/0.18+0.65*wedgeIntensity);
        float3 rimMetal=float3(0.59,0.64,0.70)+
            float3(0.12,0.14,0.17)*rimCore+
            float3(0.96,0.98,1.0)*rimCore*rimLight*0.65+
            reflectionEnabled*holo*dataBand*0.22;
        // Some scans print artwork over the clamping ring. Preserve those
        // pixels; translucency comes from alpha, not a flat replacement tint.
        // Reuse the two moving light axes, but reflect them as a neutral,
        // softer glint on clear plastic instead of metal diffraction.
        float clearGlint=reflectionEnabled*saturate(
            0.82*inkSheen/0.18+0.18*wedgeIntensity);
        float3 clearCentre=ink*0.91+float3(0.07,0.09,0.11)+
            float3(0.16,0.18,0.20)*clearGlint;
        float3 printed=lerp(ink,metallic,exposedMetal);
        float innerClear=1.0-smoothstep(0.112,0.120,r);
        float sourceAlphaBand=smoothstep(0.112,0.120,r)*
                              (1.0-smoothstep(0.155,0.170,r));
        float clearBlend=saturate(innerClear+(1.0-texel.a)*sourceAlphaBand);
        float3 disc=lerp(printed,clearCentre,clearBlend);
        disc=lerp(disc,rimMetal,rimBand);
        // The scan often has a black border. The actual 3D bevel must use its
        // own cool silver/polycarbonate material instead of sampling that ink.
        float3 outerLip=float3(0.67,0.72,0.78)*(0.88+0.12*pointLight.x)+
                        reflectionEnabled*float3(0.96,0.98,1.0)*rimLight*0.32+
                        float3(0.15,0.18,0.22)*discRim*0.18;
        disc=lerp(disc,outerLip,smoothstep(0.493,0.500,r));
        // An occasional short-lived white glint rides one intersection of
        // the primary light axis with the polished rim. Vary the moment and
        // side per cycle so it does not look like a periodic blinking star.
        if(r>0.468 && r<0.500 && reflectionEnabled>0.001 && primaryGain>0.001) {
            float glintCycle=floor(lightTime/9.3);
            float glintPhase=frac(lightTime/9.3);
            float glintChance=frac(sin((glintCycle+4.17)*18.391)*43758.5453);
            float glintMoment=lerp(0.22,0.78,
                frac(sin((glintCycle+1.73)*31.739)*43758.5453));
            float glintFade=smoothstep(glintMoment-0.055,glintMoment-0.012,glintPhase)*
                            (1.0-smoothstep(glintMoment+0.015,glintMoment+0.075,glintPhase));
            float3 glintAxis=primaryLight+centreView;
            float glintSide=frac(sin((glintCycle+8.41)*14.193)*43758.5453)>0.5 ? 1.0 : -1.0;
            float along=dot(glintAxis,tangent);
            float across=dot(glintAxis,radial)*glintSide;
            float glintPoint=exp2(-1.5*pow(along/0.045,2.0))*step(0.0,across);
            float glintRadius=exp2(-1.5*pow((r-0.487)/0.010,2.0));
            float glint=step(0.38,glintChance)*glintFade*glintPoint*
                        glintRadius*primaryGain*reflectionEnabled;
            disc+=float3(0.98,0.99,1.0)*glint*0.85;
        }
        // The innermost polycarbonate keeps its existing translucency. The
        // next annulus follows the scan's actual alpha: opaque JPEGs/PNGs keep
        // their printed art, while partially clear PNGs reveal the tray.
        float centreOpacity=lerp(1.0,0.58,innerClear);
        centreOpacity=lerp(centreOpacity,texel.a,sourceAlphaBand);
        float transparentWeight=saturate((1.0-centreOpacity)/0.42);
        // Two fine, nonrepeating directions suggest the moulded plastic's
        // minute surface grain. UVs rotate with the disc, while the panel dots
        // seen through it remain stationary. No texture upload is required.
        float centreGrain=sin(dot(d,float2(1630.0,970.0)))*
                          sin(dot(d,float2(-1180.0,1810.0)));
        float grainAmount=transparentWeight*smoothstep(0.055,0.085,r);
        disc+=float3(0.026,0.029,0.032)*centreGrain*grainAmount;
        centreOpacity=saturate(centreOpacity+
            0.045*centreGrain*grainAmount+0.055*clearGlint*transparentWeight);
        return float4(lerp(sceneClear,saturate(disc),sceneOpacity),alpha*centreOpacity);
    }

    // Printed paper/artwork. Front/back/booklet/spines sit underneath the clear
    // shell, so the plastic owns the lighting/reflection response. Do not shade
    // those scans a second time here: doing so turned white paper grey at the
    // edges and made side spines look dirty even when the source scan was white.
    float pointDiffuse=PointLightResponse(N,V,i.world).x;
    float spec=pow(saturate(dot(N,H)),22.0)*0.012;
    float illumination=0.92+0.040*ndl+0.03*fill+0.05*hemi+0.10*caseLightGain*pointDiffuse;
    bool coverPaper=(texSlot>0.5 && texSlot<2.5) || (texSlot>4.5 && texSlot<7.5);
    float3 solid=coverPaper ? base : (base*illumination+spec);
    // Fade the assembled scene's colour, not the opacity of each solid layer.
    // Otherwise a half-faded lid exposes the CD behind it before the case appears.
    float solidAlpha=(texSlot>0.5?texel.a:1.0)*alpha;
    return float4(lerp(sceneClear,saturate(solid),sceneOpacity),solidAlpha);
}
)HLSL";

void StoreRowMajor(float* dst,FXMMATRIX m) {
    XMFLOAT4X4 f{};
    XMStoreFloat4x4(&f,m);
    memcpy(dst,&f,sizeof(f));
}

std::array<float,3> PrepareTrayPlasticTint(uint8_t r,uint8_t g,uint8_t b) {
    // The default is black; a manually selected pigment is used literally.
    return {float(r)/255.0f,float(g)/255.0f,float(b)/255.0f};
}

std::wstring MarkerText(const std::wstring& value,const wchar_t* fallback) {
    std::wstring text=value.empty()?fallback:value;
    std::transform(text.begin(),text.end(),text.begin(),[](wchar_t c){return std::towupper(c);});
    if(text.size()>29) {
        const size_t middle=text.size()/2;
        const size_t split=text.find_last_of(L' ',middle);
        if(split!=std::wstring::npos && split>6 && text.size()-split>7) text[split]=L'\n';
    }
    return text;
}

void DrawMarkerText(Gdiplus::Graphics& graphics,const Gdiplus::FontFamily& family,
                    const std::wstring& text,const Gdiplus::RectF& box) {
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush ink(Gdiplus::Color(255,11,12,14));
    for(float size=98.0f;size>=30.0f;size-=2.0f) {
        Gdiplus::Font font(&family,size,Gdiplus::FontStyleRegular,Gdiplus::UnitPixel);
        Gdiplus::RectF measured;
        graphics.MeasureString(text.c_str(),-1,&font,Gdiplus::PointF(0,0),&format,&measured);
        if(measured.Width>box.Width || measured.Height>box.Height) continue;
        graphics.DrawString(text.c_str(),-1,&font,box,&format,&ink);
        return;
    }
    Gdiplus::Font font(&family,30.0f,Gdiplus::FontStyleRegular,Gdiplus::UnitPixel);
    graphics.DrawString(text.c_str(),-1,&font,box,&format,&ink);
}

std::unique_ptr<Gdiplus::Bitmap> CreateFallbackArt(bool disc,
        const std::wstring& artist,const std::wstring& album) {
    constexpr int side=1024;
    auto image=std::make_unique<Gdiplus::Bitmap>(side,side,PixelFormat32bppARGB);
    if(image->GetLastStatus()!=Gdiplus::Ok) return {};
    Gdiplus::Graphics graphics(image.get());
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    graphics.Clear(disc?Gdiplus::Color(255,204,208,212):Gdiplus::Color(255,255,255,255));

    Gdiplus::PrivateFontCollection fonts;
    if(HRSRC resource=FindResourceW(g_hInstance,MAKEINTRESOURCEW(IDR_MIAU_MARKER_FONT),RT_RCDATA)) {
        if(HGLOBAL data=LoadResource(g_hInstance,resource))
            fonts.AddMemoryFont(LockResource(data),int(SizeofResource(g_hInstance,resource)));
    }
    Gdiplus::FontFamily marker(L"Permanent Marker",&fonts);
    Gdiplus::FontFamily fallback(L"Segoe UI");
    const Gdiplus::FontFamily& family=marker.GetLastStatus()==Gdiplus::Ok?marker:fallback;
    const Gdiplus::REAL inset=disc?115.0f:95.0f;
    DrawMarkerText(graphics,family,MarkerText(artist,Tr(L"ARTISTA")),
        Gdiplus::RectF(inset,120.0f,side-2*inset,245.0f));
    DrawMarkerText(graphics,family,MarkerText(album,Tr(L"ÁLBUM")),
        Gdiplus::RectF(inset,665.0f,side-2*inset,245.0f));
    Gdiplus::Pen rule(Gdiplus::Color(255,disc?100:176,disc?104:176,disc?108:176),2.0f);
    graphics.DrawLine(&rule,165.0f,380.0f,859.0f,380.0f);
    graphics.DrawLine(&rule,165.0f,645.0f,859.0f,645.0f);
    return image;
}

std::unique_ptr<Gdiplus::Bitmap> ResizeBitmapIfNeeded(Gdiplus::Bitmap& source,UINT maxDim) {
    UINT srcW=source.GetWidth(), srcH=source.GetHeight();
    UINT width=srcW, height=srcH;
    if(srcW>maxDim || srcH>maxDim) {
        const double scale=std::min(double(maxDim)/double(srcW),double(maxDim)/double(srcH));
        width=std::max<UINT>(1,UINT(std::lround(srcW*scale)));
        height=std::max<UINT>(1,UINT(std::lround(srcH*scale)));
    }
    auto converted=std::make_unique<Gdiplus::Bitmap>(width,height,PixelFormat32bppARGB);
    Gdiplus::Graphics g(converted.get());
    g.Clear(Gdiplus::Color(0,0,0,0));
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    g.DrawImage(&source,Gdiplus::Rect(0,0,int(width),int(height)),0,0,int(srcW),int(srcH),Gdiplus::UnitPixel);
    return converted;
}

std::unique_ptr<Gdiplus::Bitmap> FitBitmapToAspect(Gdiplus::Bitmap& source,float targetAspect,bool cover,Gdiplus::Color bg,
    float overlayAlpha=0.0f,bool addCdMarks=false,double offsetXPercent=0.0,double userScalePercent=100.0) {
    (void)addCdMarks;
    constexpr UINT kCanvas=2048;
    const float clampedAspect=std::clamp(targetAspect,0.2f,8.0f);
    UINT outW=kCanvas, outH=kCanvas;
    if(clampedAspect>=1.0f) outH=std::max<UINT>(256,UINT(std::lround(double(kCanvas)/clampedAspect)));
    else outW=std::max<UINT>(256,UINT(std::lround(double(kCanvas)*clampedAspect)));
    auto canvas=std::make_unique<Gdiplus::Bitmap>(outW,outH,PixelFormat32bppARGB);
    Gdiplus::Graphics g(canvas.get());
    g.Clear(bg);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    const float srcW=float(source.GetWidth()), srcH=float(source.GetHeight());
    const float srcAspect=srcH>0.0f?srcW/srcH:1.0f;
    float drawW=float(outW), drawH=float(outH);
    if(cover) {
        if(srcAspect>clampedAspect) { drawH=float(outH); drawW=drawH*srcAspect; }
        else { drawW=float(outW); drawH=drawW/srcAspect; }
    } else {
        if(srcAspect>clampedAspect) { drawW=float(outW); drawH=drawW/srcAspect; }
        else { drawH=float(outH); drawW=drawH*srcAspect; }
    }
    const float userScale=float(std::clamp(userScalePercent,50.0,180.0)/100.0);
    drawW*=userScale; drawH*=userScale;
    const float dstX=(float(outW)-drawW)*0.5f + float(outW)*float(std::clamp(offsetXPercent,-40.0,40.0)/100.0);
    const float dstY=(float(outH)-drawH)*0.5f;
    g.DrawImage(&source,
        Gdiplus::RectF(static_cast<Gdiplus::REAL>(dstX),static_cast<Gdiplus::REAL>(dstY),
                       static_cast<Gdiplus::REAL>(drawW),static_cast<Gdiplus::REAL>(drawH)),
        0.0f,0.0f,static_cast<Gdiplus::REAL>(srcW),static_cast<Gdiplus::REAL>(srcH),Gdiplus::UnitPixel);
    if(overlayAlpha>0.0f) {
        Gdiplus::SolidBrush wash(Gdiplus::Color(BYTE(std::clamp(overlayAlpha*255.0f,0.0f,255.0f)),18,20,22));
        g.FillRectangle(&wash,0,0,int(outW),int(outH));
    }
    return canvas;
}


std::unique_ptr<Gdiplus::Bitmap> CropBookletLeftSquare(Gdiplus::Bitmap& source) {
    const UINT srcW=source.GetWidth(), srcH=source.GetHeight();
    if(srcW==0 || srcH==0) return nullptr;
    if(srcW<=srcH) {
        auto out=std::make_unique<Gdiplus::Bitmap>(srcW,srcH,PixelFormat32bppARGB);
        Gdiplus::Graphics g(out.get());
        g.Clear(Gdiplus::Color(0,0,0,0));
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
        g.DrawImage(&source,Gdiplus::Rect(0,0,int(srcW),int(srcH)),0,0,int(srcW),int(srcH),Gdiplus::UnitPixel);
        return out;
    }
    const UINT side=srcH;
    auto out=std::make_unique<Gdiplus::Bitmap>(side,side,PixelFormat32bppARGB);
    Gdiplus::Graphics g(out.get());
    g.Clear(Gdiplus::Color(0,0,0,0));
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    // For wide booklet scans keep the left page, matching the previous renderer.
    g.DrawImage(&source,Gdiplus::Rect(0,0,int(side),int(side)),0,0,int(side),int(side),Gdiplus::UnitPixel);
    return out;
}

struct ViewportRect { int x=0,y=0,w=0,h=0; };
struct SceneViewports { ViewportRect caseRect; ViewportRect discRect; };

float SmoothStep(float a,float b,float x) {
    if(a==b) return x < a ? 0.0f : 1.0f;
    x=std::clamp((x-a)/(b-a),0.0f,1.0f);
    return x*x*(3.0f-2.0f*x);
}

SceneViewports ComputeViewports(int width,int height,float lidOpen,float transitionDiscDock=-1.0f) {
    const int top=12;
    const int footer=FooterHeight(height);
    const int bottom=std::max(62,footer+16);
    const int usableH=std::max(120,height-top-bottom);
    const int usableW=std::max(120,width-24);
    SceneViewports out{};
    const bool wide=usableW >= int(usableH*1.05f);
    const float openT=SmoothStep(0.05f,0.92f,std::clamp(lidOpen,0.0f,1.0f));
    if(wide) {
        // Rebalance the split scene so the disc reads closer to true jewel-case
        // proportions and the case no longer monopolizes the whole row.
        const int gap=std::max(22,usableW/42);
        // Normal/manual opening keeps the legacy behavior: the side CD fades
        // away while the case opens. During a track-change transition, however,
        // transitionDiscDock moves from 1 (inside the case) to 0 (player at side),
        // so reserve side space progressively as the disc leaves the tray.
        const bool transitionDockActive=transitionDiscDock>=0.0f;
        const float dock=std::clamp(transitionDiscDock,0.0f,1.0f);
        const float discFrac=transitionDockActive
            ? (0.035f*dock + 0.44f*(1.0f-dock))
            : (0.44f*(1.0f-openT)+0.035f*openT);
        int discW=int(std::round(usableW*discFrac));
        int discH=std::min(usableH,std::max(24,discW));
        int caseW=std::max(120,usableW-gap-discW);
        out.caseRect={12, top, caseW, usableH};
        out.discRect={12+caseW+gap, top + (usableH-discH)/2, discW, discH};
    } else {
        const int gap=14;
        const float caseFrac=0.54f*(1.0f-openT)+0.86f*openT;
        int caseH=int(std::round(usableH*caseFrac));
        const float discScale=1.0f-openT;
        int discSide=int(std::round(std::min(float(usableW),std::max(146.0f,float(caseH)*1.02f))*discScale));
        discSide=std::max(24,discSide);
        out.caseRect={12, top, usableW, caseH};
        out.discRect={12 + (usableW-discSide)/2, top+caseH+gap, discSide, discSide};
    }
    return out;
}
}

void D3D11PrototypeRenderer::SetError(const wchar_t* where,HRESULT hr) {
    wchar_t buffer[192]{};
    swprintf_s(buffer,L"%s failed (0x%08X)",where,static_cast<unsigned>(hr));
    lastError_=buffer;
}

void D3D11PrototypeRenderer::Reset() {
    frozenSceneTexture_.Reset(); frozenSceneValid_=false;
    if(context_) context_->ClearState();
    bgra_.clear(); draws_.clear();
    std::fill(spectrumBars_.begin(),spectrumBars_.end(),0.0f);
    waveformSamples_.fill(0.0f);
    spectrumReference_=0.15f;
    waveformEnvelope_=0.0f;
    waveformDisplayGain_=1.0f;
    spectrumMasks_={};
    spectrumPaletteTarget_={0.16f,0.34f,0.48f,0.28f,0.52f,0.68f};
    spectrumPaletteCurrent_=spectrumPaletteTarget_;
    spectrumMonochromeTarget_=spectrumMonochromeCurrent_=0.0f;
    trayRightSpineSrv_.Reset(); trayLeftSpineSrv_.Reset(); traySrv_.Reset(); discSrv_.Reset(); backRightSpineSrv_.Reset(); backLeftSpineSrv_.Reset(); backSrv_.Reset(); bookletSrv_.Reset(); frontSrv_.Reset(); whiteSrv_.Reset(); sampler_.Reset();
    fadeBlendState_.Reset(); fadeVertexShader_.Reset(); fadePixelShader_.Reset();
    backdropPixelShader_.Reset(); msaaTarget_.Reset(); msaaTexture_.Reset();
    blendState_.Reset(); depthTransparent_.Reset(); depthOpaque_.Reset(); rasterizer_.Reset(); constantBuffer_.Reset();
    indexBuffer_.Reset(); vertexBuffer_.Reset(); inputLayout_.Reset(); pixelShader_.Reset(); vertexShader_.Reset();
    depthView_.Reset(); depthTexture_.Reset(); staging_.Reset(); target_.Reset(); renderTexture_.Reset(); context_.Reset(); device_.Reset();
    width_=height_=0; indexCount_=0; sceneRadius_=1.25f;
    loadedFrontPath_.clear(); loadedBookletPath_.clear(); loadedBackPath_.clear(); loadedDiscPath_.clear(); loadedTrayPath_.clear();
    artworkTexturesReady_=false;
    previousArtwork_={};
    ++artworkGeneration_;
    readyArtwork_.reset();
    for(int p=0;p<7;++p) {
        partValid_[p]=false;
        for(int k=0;k<3;++k) { partMin_[p][k]=0; partMax_[p][k]=0; partCenter_[p][k]=0; }
    }
}

bool D3D11PrototypeRenderer::CreateSolidWhiteTexture() {
    const uint32_t pixel = 0xFFFFFFFFu;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 1;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> tex;
    D3D11_SUBRESOURCE_DATA init{}; init.pSysMem=&pixel; init.SysMemPitch=sizeof(pixel);
    HRESULT hr=device_->CreateTexture2D(&td,&init,&tex);
    if(FAILED(hr)) { SetError(L"CreateTexture2D white",hr); return false; }
    hr=device_->CreateShaderResourceView(tex.Get(),nullptr,&whiteSrv_);
    if(FAILED(hr)) { SetError(L"CreateShaderResourceView white",hr); return false; }
    return true;
}

bool D3D11PrototypeRenderer::UploadArtworkTexture(const uint8_t* rgba,UINT width,UINT height,
    const wchar_t* label,ComPtr<ID3D11ShaderResourceView>& outSrv) {
    if(!device_ || !rgba || !width || !height) return false;
    // Artwork is decoded on a background worker that has a D3D device but no
    // immediate context. Build the small mip chain there, then upload once.
    std::vector<std::vector<uint8_t>> mipPixels;
    std::vector<std::pair<UINT,UINT>> mipSizes;
    const uint8_t* previous=rgba;
    UINT previousWidth=width,previousHeight=height;
    while(previousWidth>1 || previousHeight>1) {
        const UINT nextWidth=std::max(1u,previousWidth/2u);
        const UINT nextHeight=std::max(1u,previousHeight/2u);
        auto& next=mipPixels.emplace_back(size_t(nextWidth)*size_t(nextHeight)*4u);
        for(UINT y=0;y<nextHeight;++y) for(UINT x=0;x<nextWidth;++x) {
            unsigned sum[4]{};
            for(UINT yy=0;yy<2;++yy) for(UINT xx=0;xx<2;++xx) {
                const UINT sourceX=std::min(previousWidth-1,2*x+xx);
                const UINT sourceY=std::min(previousHeight-1,2*y+yy);
                const uint8_t* pixel=previous+(size_t(sourceY)*previousWidth+sourceX)*4u;
                for(int channel=0;channel<4;++channel) sum[channel]+=pixel[channel];
            }
            uint8_t* pixel=next.data()+(size_t(y)*nextWidth+x)*4u;
            for(int channel=0;channel<4;++channel) pixel[channel]=uint8_t((sum[channel]+2u)/4u);
        }
        mipSizes.emplace_back(nextWidth,nextHeight);
        previous=next.data(); previousWidth=nextWidth; previousHeight=nextHeight;
    }
    std::vector<D3D11_SUBRESOURCE_DATA> levels(mipPixels.size()+1);
    levels[0].pSysMem=rgba; levels[0].SysMemPitch=width*4u;
    for(size_t i=0;i<mipPixels.size();++i) {
        levels[i+1].pSysMem=mipPixels[i].data();
        levels[i+1].SysMemPitch=mipSizes[i].first*4u;
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width=width; td.Height=height; td.MipLevels=UINT(levels.size()); td.ArraySize=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count=1;
    td.Usage=D3D11_USAGE_IMMUTABLE;
    td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr=device_->CreateTexture2D(&td,levels.data(),&texture);
    if(FAILED(hr)) { SetError((std::wstring(L"CreateTexture2D mip ")+label).c_str(),hr); return false; }
    hr=device_->CreateShaderResourceView(texture.Get(),nullptr,&outSrv);
    if(FAILED(hr)) { SetError((std::wstring(L"CreateSRV mip ")+label).c_str(),hr); return false; }
    return true;
}

void D3D11PrototypeRenderer::ExtractCoverPalette(Gdiplus::Bitmap& cover) {
    struct Bin { float weight=0,red=0,green=0,blue=0; } bins[12]{};
    const UINT width=cover.GetWidth(),height=cover.GetHeight();
    int nonBlackSamples=0,colorSamples=0;
    for(UINT gy=0;gy<24;++gy) for(UINT gx=0;gx<24;++gx) {
        const UINT x=std::min(width-1,(gx*2+1)*width/48);
        const UINT y=std::min(height-1,(gy*2+1)*height/48);
        Gdiplus::Color pixel;
        if(cover.GetPixel(x,y,&pixel)!=Gdiplus::Ok || pixel.GetA()<180) continue;
        const float red=pixel.GetR()/255.0f,green=pixel.GetG()/255.0f,blue=pixel.GetB()/255.0f;
        const float high=std::max({red,green,blue}),low=std::min({red,green,blue});
        const float chroma=high-low;
        const float light=0.2126f*red+0.7152f*green+0.0722f*blue;
        if(light>=0.08f) ++nonBlackSamples;
        if(chroma<0.11f || light<0.08f || light>0.90f) continue;
        ++colorSamples;
        float hue=0.0f;
        if(high==red) hue=(green-blue)/chroma;
        else if(high==green) hue=2.0f+(blue-red)/chroma;
        else hue=4.0f+(red-green)/chroma;
        if(hue<0.0f) hue+=6.0f;
        const int index=std::clamp(int(hue*2.0f),0,11);
        const float weight=0.35f+chroma;
        bins[index].weight+=weight;
        bins[index].red+=red*weight;
        bins[index].green+=green*weight;
        bins[index].blue+=blue*weight;
    }
    auto clusterWeight=[&](int center) {
        return bins[(center+11)%12].weight*0.5f+bins[center].weight+
               bins[(center+1)%12].weight*0.5f;
    };
    int first=0,second=-1;
    for(int i=1;i<12;++i) if(clusterWeight(i)>clusterWeight(first)) first=i;
    if(clusterWeight(first)<=0.0f || colorSamples<std::max(6,nonBlackSamples/30)) {
        spectrumPaletteTarget_={0.96f,0.96f,0.96f,0.48f,0.48f,0.48f};
        spectrumMonochromeTarget_=1.0f;
        return;
    }
    spectrumMonochromeTarget_=0.0f;
    for(int i=0;i<12;++i) {
        const int distance=std::min((i-first+12)%12,(first-i+12)%12);
        if(distance<3 || clusterWeight(i)<clusterWeight(first)*0.35f) continue;
        if(second<0 || clusterWeight(i)>clusterWeight(second)) second=i;
    }
    auto average=[&](int index,int channel) {
        float weighted=0.0f,weight=0.0f;
        for(int offset=-1;offset<=1;++offset) {
            const auto& bin=bins[(index+offset+12)%12];
            const float influence=offset==0?1.0f:0.5f;
            weighted+=(channel==0?bin.red:channel==1?bin.green:bin.blue)*influence;
            weight+=bin.weight*influence;
        }
        const float value=weighted/std::max(weight,0.0001f);
        return std::clamp(value,0.10f,0.88f);
    };
    for(int channel=0;channel<3;++channel) {
        const float main=average(first,channel);
        spectrumPaletteTarget_[channel]=main;
        spectrumPaletteTarget_[channel+3]=second>=0?average(second,channel):
            std::clamp(main*0.65f+0.19f,0.10f,0.88f);
    }
}

bool D3D11PrototypeRenderer::LoadPackedTextureResource(int resourceId,const wchar_t* label,ComPtr<ID3D11ShaderResourceView>& outSrv) {
    outSrv.Reset();
    HRSRC res=FindResourceW(g_hInstance,MAKEINTRESOURCEW(resourceId),RT_RCDATA);
    if(!res) { SetErrorText(std::wstring(L"RECURSO TEXTURA: FindResource falló: ")+label); return false; }
    HGLOBAL loaded=LoadResource(g_hInstance,res);
    if(!loaded) { SetErrorText(std::wstring(L"RECURSO TEXTURA: LoadResource falló: ")+label); return false; }
    const DWORD size=SizeofResource(g_hInstance,res);
    const auto* data=static_cast<const uint8_t*>(LockResource(loaded));
    if(!data || size<16) { SetErrorText(std::wstring(L"RECURSO TEXTURA inválido: ")+label); return false; }
    if(memcmp(data,"MIAUTEX1",8)!=0) { SetErrorText(std::wstring(L"RECURSO TEXTURA magic inválido: ")+label); return false; }
    uint32_t width=0,height=0;
    memcpy(&width,data+8,4); memcpy(&height,data+12,4);
    const uint64_t needed=16ull+uint64_t(width)*uint64_t(height)*4ull;
    if(width==0 || height==0 || width>16384 || height>16384 || needed>size) {
        SetErrorText(std::wstring(L"RECURSO TEXTURA tamaño inválido: ")+label); return false;
    }
    return UploadArtworkTexture(data+16,width,height,label,outSrv);
}


bool D3D11PrototypeRenderer::LoadTextureFromFile(const std::filesystem::path& path,ComPtr<ID3D11ShaderResourceView>& outSrv) {
    if(path.empty() || !device_) return false;
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec)) return false;

    Gdiplus::Bitmap source(path.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) {
        SetErrorText(L"ARTE D3D: no se pudo abrir " + path.wstring());
        return false;
    }
    constexpr UINT kMaxTexture=4096;
    auto converted=ResizeBitmapIfNeeded(source,kMaxTexture);
    if(!converted) return false;

    const UINT width=converted->GetWidth(), height=converted->GetHeight();
    Gdiplus::Rect rect(0,0,int(width),int(height));
    Gdiplus::BitmapData data{};
    if(converted->LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) {
        SetErrorText(L"ARTE D3D: LockBits falló para " + path.wstring());
        return false;
    }
    std::vector<uint8_t> rgba(size_t(width)*size_t(height)*4u);
    const auto* scan=static_cast<const uint8_t*>(data.Scan0);
    const int stride=data.Stride;
    for(UINT y=0;y<height;++y) {
        const uint8_t* srcRow = stride>=0 ? scan + size_t(y)*size_t(stride)
                                          : scan + size_t(height-1-y)*size_t(-stride);
        uint8_t* dstRow=rgba.data()+size_t(y)*size_t(width)*4u;
        for(UINT x=0;x<width;++x) {
            dstRow[x*4+0]=srcRow[x*4+2];
            dstRow[x*4+1]=srcRow[x*4+1];
            dstRow[x*4+2]=srcRow[x*4+0];
            dstRow[x*4+3]=srcRow[x*4+3];
        }
    }
    converted->UnlockBits(&data);

    // The GDI player panel is drawn after the 3D disc. Detect meaningful
    // transparency only in the clamping annulus, never in the outside margin
    // of a circular PNG, so its dots cannot cover an opaque printed ring.
    if(&outSrv==&discSrv_) {
        constexpr size_t bins=30;
        std::array<size_t,bins> samples{},clearSamples{};
        discClearOuterRadius_=0.112f;
        for(UINT y=0;y<height;y+=6) for(UINT x=0;x<width;x+=6) {
            const float u=(float(x)+0.5f)/float(width)-0.5f;
            const float v=(float(y)+0.5f)/float(height)-0.5f;
            const float radius2=u*u+v*v;
            if(radius2<0.105f*0.105f || radius2>0.165f*0.165f) continue;
            const size_t bin=std::min(bins-1,size_t((std::sqrt(radius2)-0.105f)/0.002f));
            ++samples[bin];
            if(rgba[(size_t(y)*width+x)*4u+3u]<248) ++clearSamples[bin];
        }
        for(size_t bin=0;bin<bins;++bin) {
            // Conservative radial extent for the separate GDI panel overlay.
            // The 3D disc itself still uses each pixel's precise alpha.
            if(samples[bin]>=8 && clearSamples[bin]*2>samples[bin])
                discClearOuterRadius_=std::max(discClearOuterRadius_,0.105f+0.002f*float(bin+1));
        }
    }

    const bool uploaded=UploadArtworkTexture(rgba.data(),width,height,L"arte",outSrv);
    if(!uploaded && &outSrv==&discSrv_) discClearOuterRadius_=0.112f;
    return uploaded;
}

bool D3D11PrototypeRenderer::CreateTextureFromBitmap(Gdiplus::Bitmap& bitmap,const wchar_t* label,ComPtr<ID3D11ShaderResourceView>& outSrv) {
    if(!device_ || bitmap.GetWidth()==0 || bitmap.GetHeight()==0) return false;
    auto converted=ResizeBitmapIfNeeded(bitmap,4096);
    if(!converted) return false;
    const UINT width=converted->GetWidth(), height=converted->GetHeight();
    Gdiplus::Rect rect(0,0,int(width),int(height));
    Gdiplus::BitmapData data{};
    if(converted->LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) {
        SetErrorText(std::wstring(L"ARTE D3D: LockBits falló para ")+label);
        return false;
    }
    std::vector<uint8_t> rgba(size_t(width)*size_t(height)*4u);
    const auto* scan=static_cast<const uint8_t*>(data.Scan0);
    const int stride=data.Stride;
    for(UINT y=0;y<height;++y) {
        const uint8_t* srcRow = stride>=0 ? scan + size_t(y)*size_t(stride)
                                          : scan + size_t(height-1-y)*size_t(-stride);
        uint8_t* dstRow=rgba.data()+size_t(y)*size_t(width)*4u;
        for(UINT x=0;x<width;++x) {
            dstRow[x*4+0]=srcRow[x*4+2];
            dstRow[x*4+1]=srcRow[x*4+1];
            dstRow[x*4+2]=srcRow[x*4+0];
            dstRow[x*4+3]=srcRow[x*4+3];
        }
    }
    converted->UnlockBits(&data);
    return UploadArtworkTexture(rgba.data(),width,height,label,outSrv);
}

bool D3D11PrototypeRenderer::LoadBackFoldTextures(const std::filesystem::path& path) {
    if(path.empty() || !device_) return false;
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec)) return false;
    Gdiplus::Bitmap source(path.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) {
        SetErrorText(L"ARTE D3D: no se pudo abrir back " + path.wstring());
        return false;
    }
    BackColorCorrection savedCorrection{};
    std::unique_ptr<Gdiplus::Bitmap> correctedSource;
    Gdiplus::Bitmap* sourceForTexture=&source;
    if(backColorCorrectionEnabled_ && LoadSavedBackColorCorrection(path,savedCorrection)) {
        correctedSource=CorrectBackBitmap(source,savedCorrection);
        if(correctedSource) sourceForTexture=correctedSource.get();
    }
    const int sw=int(sourceForTexture->GetWidth()), sh=int(sourceForTexture->GetHeight());
    const bool printed=HasPrintedSpines(sw,sh);
    double frac=printed ?
        std::clamp(double(JEWEL_CASE_CONFIG.spine)/double(JEWEL_CASE_CONFIG.backWidth),0.01,0.12) :
        std::clamp((double(JEWEL_CASE_CONFIG.spine)/double(JEWEL_CASE_CONFIG.backHeight))*(double(sh)/double(sw)),0.015,0.10);
    const int leftW=std::clamp(int(std::lround(sw*frac)),1,std::max(1,sw/3));
    const int rightW=leftW;
    const int centerX=printed?leftW:0;
    const int centerW=printed?std::max(1,sw-leftW-rightW):sw;

    auto crop=[&](int sx,int cw)->std::unique_ptr<Gdiplus::Bitmap> {
        auto out=std::make_unique<Gdiplus::Bitmap>(cw,sh,PixelFormat32bppARGB);
        Gdiplus::Graphics g(out.get());
        g.Clear(Gdiplus::Color(255,0,0,0));
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.DrawImage(sourceForTexture,Gdiplus::Rect(0,0,cw,sh),sx,0,cw,sh,Gdiplus::UnitPixel);
        return out;
    };
    auto centerCrop=crop(centerX,centerW);
    auto leftCrop=crop(0,leftW);
    auto rightCrop=crop(std::max(0,sw-rightW),rightW);
    const float centerAspect=JEWEL_CASE_CONFIG.backCenter/JEWEL_CASE_CONFIG.backHeight;
    auto centerFit=FitBitmapToAspect(*centerCrop,centerAspect,true,Gdiplus::Color(255,0,0,0),0.0f,false,backOffsetXPercent_,backScalePercent_);
    // Keep the spine textures as the *exact* left/right edge strips from the back scan.
    // Important: the exposed 3D spine meshes are mirrored relative to the flat scan
    // orientation, so the visible LEFT spine in the viewer corresponds to the RIGHT
    // strip of the unfolded back image, and vice versa. Swapping the assignments here
    // preserves the real folded-paper continuity and prevents the tiny piece of the
    // neighbouring panel from appearing on the wrong side.
    if(!centerFit || !leftCrop || !rightCrop) return false;
    ComPtr<ID3D11ShaderResourceView> centerSrv,leftSrv,rightSrv;
    if(!CreateTextureFromBitmap(*centerFit,L"back centro",centerSrv)) return false;
    if(!CreateTextureFromBitmap(*leftCrop,L"back strip izquierdo (scan)",leftSrv)) return false;
    if(!CreateTextureFromBitmap(*rightCrop,L"back strip derecho (scan)",rightSrv)) return false;
    backSrv_=centerSrv;
    backLeftSpineSrv_=rightSrv;
    backRightSpineSrv_=leftSrv;
    loadedBackPath_=path;
    return true;
}

bool D3D11PrototypeRenderer::LoadTrayFoldTextures(const std::filesystem::path& path) {
    if(path.empty() || !device_) return false;
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec)) return false;
    Gdiplus::Bitmap source(path.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) {
        SetErrorText(L"ARTE D3D: no se pudo abrir tray " + path.wstring());
        return false;
    }

    // Normalize every tray scan to the physical unfolded rear-inlay proportion
    // (150 x 118 mm). Wide scans such as the Supertramp reference are only
    // centre-cropped by the tiny excess; compact scans (~1.20 aspect) are
    // stretched ONLY in X until they reach the same 150:118 footprint. This is
    // deliberate for Tray only, per UI/artwork requirements, so all releases
    // occupy the same physical area in the jewel case.
    const int srcW=int(source.GetWidth()), srcH=int(source.GetHeight());
    const double targetAspect=double(JEWEL_CASE_CONFIG.backWidth)/double(JEWEL_CASE_CONFIG.backHeight); // 150/118
    const double srcAspect=double(srcW)/double(srcH);
    const int normalizedH=srcH;
    const int normalizedW=std::max(1,int(std::lround(normalizedH*targetAspect)));
    auto normalized=std::make_unique<Gdiplus::Bitmap>(normalizedW,normalizedH,PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(normalized.get());
        g.Clear(Gdiplus::Color(255,0,0,0));
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
        if(srcAspect<=targetAspect) {
            // Compact tray: keep full height and intentionally stretch X to the
            // standard footprint so it reaches both fold lines consistently.
            g.DrawImage(&source,Gdiplus::Rect(0,0,normalizedW,normalizedH),
                        0,0,srcW,srcH,Gdiplus::UnitPixel);
        } else {
            // Already wide enough: preserve geometry and take the centred 150:118
            // region. Supertramp-like scans only lose a very small edge sliver.
            const int cropW=std::max(1,int(std::lround(srcH*targetAspect)));
            const int cropX=std::max(0,(srcW-cropW)/2);
            g.DrawImage(&source,Gdiplus::Rect(0,0,normalizedW,normalizedH),
                        cropX,0,std::min(cropW,srcW-cropX),srcH,Gdiplus::UnitPixel);
        }
    }

    const int nw=int(normalized->GetWidth()), nh=int(normalized->GetHeight());
    // Once normalized, EVERY tray uses the same real folded-paper split as Back:
    // 6.5 mm left flap + 137 mm centre + 6.5 mm right flap = 150 mm.
    const double flapFrac=double(JEWEL_CASE_CONFIG.spine)/double(JEWEL_CASE_CONFIG.backWidth);
    const int leftW=std::clamp(int(std::lround(nw*flapFrac)),1,std::max(1,nw/3));
    const int rightW=leftW;
    const int centerX=leftW;
    const int centerW=std::max(1,nw-leftW-rightW);

    auto crop=[&](int sx,int cw)->std::unique_ptr<Gdiplus::Bitmap> {
        auto out=std::make_unique<Gdiplus::Bitmap>(cw,nh,PixelFormat32bppARGB);
        Gdiplus::Graphics g(out.get());
        g.Clear(Gdiplus::Color(255,0,0,0));
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
        g.DrawImage(normalized.get(),Gdiplus::Rect(0,0,cw,nh),sx,0,cw,nh,Gdiplus::UnitPixel);
        return out;
    };

    auto centerCrop=crop(centerX,centerW);
    auto leftCrop=crop(0,leftW);
    auto rightCrop=crop(std::max(0,nw-rightW),rightW);
    const float centerAspect=JEWEL_CASE_CONFIG.backCenter/JEWEL_CASE_CONFIG.backHeight; // 137/118
    auto centerFit=FitBitmapToAspect(*centerCrop,centerAspect,true,Gdiplus::Color(255,0,0,0),0.0f,false,
                                     trayOffsetXPercent_,trayScalePercent_);
    if(!centerFit || !leftCrop || !rightCrop) return false;

    ComPtr<ID3D11ShaderResourceView> centerSrv,leftSrv,rightSrv;
    if(!CreateTextureFromBitmap(*centerFit,L"tray centro normalizado",centerSrv)) return false;
    if(!CreateTextureFromBitmap(*leftCrop,L"tray pestaña izquierda normalizada",leftSrv)) return false;
    if(!CreateTextureFromBitmap(*rightCrop,L"tray pestaña derecha normalizada",rightSrv)) return false;

    traySrv_=centerSrv;
    // Folded paper orientation is mirrored when viewed from the inside.
    trayLeftSpineSrv_=rightSrv;
    trayRightSpineSrv_=leftSrv;
    loadedTrayPath_=path;
    return true;
}

bool D3D11PrototypeRenderer::LoadTextureCoverFit(const std::filesystem::path& path,float targetAspect,double offsetXPercent,double scalePercent,ComPtr<ID3D11ShaderResourceView>& outSrv) {
    if(path.empty() || !device_) return false;
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec)) return false;
    Gdiplus::Bitmap source(path.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) {
        SetErrorText(L"ARTE D3D: no se pudo abrir " + path.wstring());
        return false;
    }
    if(&outSrv==&frontSrv_) ExtractCoverPalette(source);
    auto fitted=FitBitmapToAspect(source,targetAspect,true,Gdiplus::Color(255,0,0,0),0.0f,false,offsetXPercent,scalePercent);
    if(!fitted) return false;
    CLSID unused{}; (void)unused;
    // Save through the normal texture loader path by temporarily reusing the bitmap conversion block.
    const UINT width=fitted->GetWidth(), height=fitted->GetHeight();
    Gdiplus::Rect rect(0,0,int(width),int(height));
    Gdiplus::BitmapData data{};
    if(fitted->LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) {
        SetErrorText(L"ARTE D3D: LockBits falló para canvas ajustado");
        return false;
    }
    std::vector<uint8_t> rgba(size_t(width)*size_t(height)*4u);
    const auto* scan=static_cast<const uint8_t*>(data.Scan0);
    const int stride=data.Stride;
    for(UINT y=0;y<height;++y) {
        const uint8_t* srcRow = stride>=0 ? scan + size_t(y)*size_t(stride)
                                          : scan + size_t(height-1-y)*size_t(-stride);
        uint8_t* dstRow=rgba.data()+size_t(y)*size_t(width)*4u;
        for(UINT x=0;x<width;++x) {
            dstRow[x*4+0]=srcRow[x*4+2]; dstRow[x*4+1]=srcRow[x*4+1]; dstRow[x*4+2]=srcRow[x*4+0]; dstRow[x*4+3]=srcRow[x*4+3];
        }
    }
    fitted->UnlockBits(&data);
    return UploadArtworkTexture(rgba.data(),width,height,L"portada ajustada",outSrv);
}

bool D3D11PrototypeRenderer::LoadTrayCompositeTexture(const std::filesystem::path& path,float targetAspect,double offsetXPercent,double scalePercent,ComPtr<ID3D11ShaderResourceView>& outSrv) {
    if(path.empty() || !device_) return false;
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec)) return false;
    Gdiplus::Bitmap source(path.c_str());
    if(source.GetLastStatus()!=Gdiplus::Ok || source.GetWidth()==0 || source.GetHeight()==0) {
        SetErrorText(L"ARTE D3D: no se pudo abrir " + path.wstring());
        return false;
    }
    auto fitted=FitBitmapToAspect(source,targetAspect,true,Gdiplus::Color(255,0,0,0),0.0f,false,offsetXPercent,scalePercent);
    if(!fitted) return false;
    const UINT width=fitted->GetWidth(), height=fitted->GetHeight();
    Gdiplus::Rect rect(0,0,int(width),int(height));
    Gdiplus::BitmapData data{};
    if(fitted->LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok) {
        SetErrorText(L"ARTE D3D: LockBits falló para tray ajustado");
        return false;
    }
    std::vector<uint8_t> rgba(size_t(width)*size_t(height)*4u);
    const auto* scan=static_cast<const uint8_t*>(data.Scan0);
    const int stride=data.Stride;
    for(UINT y=0;y<height;++y) {
        const uint8_t* srcRow = stride>=0 ? scan + size_t(y)*size_t(stride)
                                          : scan + size_t(height-1-y)*size_t(-stride);
        uint8_t* dstRow=rgba.data()+size_t(y)*size_t(width)*4u;
        for(UINT x=0;x<width;++x) {
            dstRow[x*4+0]=srcRow[x*4+2]; dstRow[x*4+1]=srcRow[x*4+1]; dstRow[x*4+2]=srcRow[x*4+0]; dstRow[x*4+3]=srcRow[x*4+3];
        }
    }
    fitted->UnlockBits(&data);
    return UploadArtworkTexture(rgba.data(),width,height,L"tray ajustado",outSrv);
}

void D3D11PrototypeRenderer::SetArtworkTuning(const ConfigSnapshot& config) {
    scene_=config.scene;
    discRainbowEnabled_=config.discRainbowEnabled;
    spectrumBars_.resize(std::clamp(scene_.barCount,8,64));
    renderQualityMode_=std::clamp(config.renderQualityMode,0,2);
    backgroundVisualizerMode_=std::clamp(config.backgroundVisualizerMode,0,3);
    plasticPresence_=config.plasticPresenceEnabled ? std::clamp(config.plasticPresence,0,100) : 0;
    caseReflections_=config.caseReflectionsEnabled ? std::clamp(config.caseReflections,0,100) : 0;
    caseLight_=config.caseLightEnabled ? std::clamp(config.caseLight,0,100) : 0;
    const bool correctionChanged=backColorCorrectionEnabled_!=config.backColorCorrectionEnabled;
    backColorCorrectionEnabled_=config.backColorCorrectionEnabled;
    backPlasticFilmEnabled_=config.backPlasticFilmEnabled;
    backReflectionsEnabled_=config.backReflectionsEnabled;
    backShellEnabled_=config.backShellEnabled;
    const double nextBackX=config.backOffsetXPercent;
    const double nextBackScale=config.backScalePercent;
    const double nextSpineFraction=std::clamp(config.spineFraction,0.01,0.12);
    const double nextTrayX=config.trayOffsetXPercent;
    const double nextTrayScale=config.trayScalePercent;
    const bool backChanged=std::abs(nextBackX-backOffsetXPercent_)>0.001 ||
        std::abs(nextBackScale-backScalePercent_)>0.001 ||
        std::abs(nextSpineFraction-spineFraction_)>0.0001;
    const bool trayChanged=std::abs(nextTrayX-trayOffsetXPercent_)>0.001 ||
        std::abs(nextTrayScale-trayScalePercent_)>0.001;
    frontOffsetXPercent_=config.frontOffsetXPercent;
    frontScalePercent_=config.frontScalePercent;
    bookletOffsetXPercent_=config.bookletOffsetXPercent;
    bookletScalePercent_=config.bookletScalePercent;
    backOffsetXPercent_=nextBackX;
    backScalePercent_=nextBackScale;
    spineFraction_=nextSpineFraction;
    trayOffsetXPercent_=nextTrayX;
    trayScalePercent_=nextTrayScale;
    discOffsetXPercent_=config.discOffsetXPercent;
    discScalePercent_=config.discScalePercent;

    // Back/tray calibration is baked into fitted textures. The rigid plastic and
    // artwork meshes stay fixed, while the source image is reframed live.
    if(correctionChanged && device_ && artworkPaths_.back && !artworkPaths_.back->empty()) {
        ReloadBackArtwork();
    } else if(backChanged && device_ && artworkPaths_.back && !artworkPaths_.back->empty()) {
        LoadBackFoldTextures(*artworkPaths_.back);
    }

    // Tray calibration is baked into a fitted texture because the tray plastic
    // itself must not move or scale. Refresh only that texture when a live slider
    // actually changes, rather than reloading every artwork slot each frame.
    if(trayChanged && device_ && artworkPaths_.tray && !artworkPaths_.tray->empty()) {
        LoadTrayFoldTextures(*artworkPaths_.tray);
    }
}

void D3D11PrototypeRenderer::RefreshTrayFallbackColor() {
    std::filesystem::path folder;
    const std::optional<std::filesystem::path>* paths[]{
        &artworkPaths_.back,&artworkPaths_.front,&artworkPaths_.disc,&artworkPaths_.booklet,&artworkPaths_.tray};
    for(const auto* candidate:paths) if(*candidate && !(*candidate)->empty()) {
        folder=(*candidate)->parent_path();
        if(!folder.empty()) break;
    }
    const auto color=ResolveTrayFallbackColor(folder);
    const auto prepared=PrepareTrayPlasticTint(color.rgb[0],color.rgb[1],color.rgb[2]);
    trayFallbackColor_[0]=prepared[0];
    trayFallbackColor_[1]=prepared[1];
    trayFallbackColor_[2]=prepared[2];
}

void D3D11PrototypeRenderer::ReloadTrayFallbackColor() {
    RefreshTrayFallbackColor();
}

bool D3D11PrototypeRenderer::ReloadAlbumTextures() {
    RefreshTrayFallbackColor();
    if(!device_) return true;
    artworkTexturesReady_=false;

    // Reset each slot to the embedded diagnostics first, so a missing image in
    // a new album never leaves the previous album's artwork visible.
    if(!LoadFallbackTextures()) return false;
    // A missing booklet is blank paper, not a duplicate of the front cover.
    bookletSrv_.Reset();
    backLeftSpineSrv_.Reset();
    backRightSpineSrv_.Reset();
    trayLeftSpineSrv_.Reset();
    trayRightSpineSrv_.Reset();
    if(!LoadPackedTextureResource(IDR_MIAU_TRAY,L"tray fallback",traySrv_)) return false;
    loadedFrontPath_.clear(); loadedBookletPath_.clear(); loadedBackPath_.clear(); loadedDiscPath_.clear(); loadedTrayPath_.clear();

    const std::optional<std::filesystem::path> frontPath = artworkPaths_.front ? artworkPaths_.front : artworkPaths_.booklet;
    if(frontPath && LoadTextureCoverFit(*frontPath,1.0f,0.0,100.0,frontSrv_)) loadedFrontPath_=*frontPath;
    const std::optional<std::filesystem::path> bookletPath = artworkPaths_.booklet;
    if(bookletPath && device_) {
        std::error_code ec;
        if(std::filesystem::is_regular_file(*bookletPath,ec)) {
            Gdiplus::Bitmap bookletSource(bookletPath->c_str());
            if(bookletSource.GetLastStatus()==Gdiplus::Ok && bookletSource.GetWidth()>0 && bookletSource.GetHeight()>0) {
                auto bookletCrop=CropBookletLeftSquare(bookletSource);
                auto fitted=bookletCrop?FitBitmapToAspect(*bookletCrop,1.0f,true,Gdiplus::Color(255,0,0,0),0.0f,false,0.0,100.0):nullptr;
                if(fitted && CreateTextureFromBitmap(*fitted,L"booklet",bookletSrv_)) loadedBookletPath_=*bookletPath;
            }
        }
    }
    if(artworkPaths_.back) LoadBackFoldTextures(*artworkPaths_.back);
    if(artworkPaths_.disc && LoadTextureFromFile(*artworkPaths_.disc,discSrv_)) loadedDiscPath_=*artworkPaths_.disc;
    if(artworkPaths_.tray) LoadTrayFoldTextures(*artworkPaths_.tray);
    artworkTexturesReady_=true;
    lastError_.clear();
    return true;
}

bool D3D11PrototypeRenderer::LoadFallbackTextures() {
    auto paper=CreateFallbackArt(false,fallbackArtist_,fallbackAlbum_);
    auto silver=CreateFallbackArt(true,fallbackArtist_,fallbackAlbum_);
    if(!paper || !silver) return false;
    discClearOuterRadius_=0.112f;
    if(!CreateTextureFromBitmap(*paper,L"front fallback",frontSrv_)) return false;
    // Front and Back share the same clean white insert when neither has art.
    backSrv_=frontSrv_;
    return CreateTextureFromBitmap(*silver,L"disc fallback",discSrv_);
}

void D3D11PrototypeRenderer::LoadArtwork(const ArtworkPaths& artwork,const TrackMetadata* track,bool crossfade) {
    QueueArtwork(artwork,track,true,crossfade);
}

void D3D11PrototypeRenderer::PrefetchArtwork(const ArtworkPaths& artwork,const TrackMetadata* track) {
    QueueArtwork(artwork,track,false);
}

void D3D11PrototypeRenderer::QueueArtwork(const ArtworkPaths& artwork,const TrackMetadata* track,bool commit,bool crossfade) {
    if(!crossfade) previousArtwork_={};
    const std::wstring artist=track?track->artist:std::wstring{};
    const std::wstring album=track?track->album:std::wstring{};
    const std::array<std::optional<std::filesystem::path>,5> paths{
        artwork.front,artwork.back,artwork.disc,artwork.booklet,artwork.tray};
    std::array<std::filesystem::file_time_type,5> times{};
    for(size_t i=0;i<paths.size();++i) if(paths[i]) {
        std::error_code ec;
        times[i]=std::filesystem::last_write_time(*paths[i],ec);
    }
    const bool unchanged=artworkPaths_.front==artwork.front && artworkPaths_.back==artwork.back &&
        artworkPaths_.disc==artwork.disc && artworkPaths_.booklet==artwork.booklet &&
        artworkPaths_.tray==artwork.tray && artworkTimes_==times &&
        fallbackArtist_==artist && fallbackAlbum_==album;
    if(unchanged) {
        if(!crossfade) artworkCrossfadeRequested_=false;
        artworkCommitRequested_|=commit;
        PumpArtwork();
        return;
    }
    artworkPaths_=artwork;
    artworkTimes_=times;
    fallbackArtist_=artist;
    fallbackAlbum_=album;
    ++artworkGeneration_;
    artworkCommitRequested_=commit;
    artworkCrossfadeRequested_=crossfade;
    readyArtwork_.reset();
    PumpArtwork();
}

bool D3D11PrototypeRenderer::ReloadBackArtwork() {
    if(!device_ || !artworkPaths_.back || artworkPaths_.back->empty()) return false;
    readyArtwork_.reset();
    RefreshTrayFallbackColor();
    ++artworkGeneration_;
    const bool ok=LoadBackFoldTextures(*artworkPaths_.back);
    if(ok) {
        committedArtworkGeneration_=artworkGeneration_;
        failedArtworkGeneration_=0;
        artworkCommitRequested_=false;
    } else {
        failedArtworkGeneration_=artworkGeneration_;
    }
    return ok;
}

void D3D11PrototypeRenderer::ClearArtwork() {
    QueueArtwork({},nullptr,true);
}

void D3D11PrototypeRenderer::PumpArtwork() {
    if(!device_) return;
    if(artworkFuture_.valid()) {
        if(artworkFuture_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try {
                auto prepared=artworkFuture_.get();
                if(futureArtworkGeneration_==artworkGeneration_) {
                    if(prepared && prepared->artworkTexturesReady_) readyArtwork_=std::move(prepared);
                    else failedArtworkGeneration_=artworkGeneration_;
                }
            } catch (...) {
                // Keep the current scene alive if a damaged artwork file fails.
                failedArtworkGeneration_=futureArtworkGeneration_;
            }
        } else return;
    }
    if(readyArtwork_ && artworkCommitRequested_) {
        if(artworkCrossfadeRequested_ && frontSrv_) {
            for(UINT slot=1;slot<previousArtwork_.size();++slot) previousArtwork_[slot]=TextureForSlot(slot);
            artworkFadeStart_=std::chrono::steady_clock::now();
        }
        frontSrv_=std::move(readyArtwork_->frontSrv_);
        bookletSrv_=std::move(readyArtwork_->bookletSrv_);
        backSrv_=std::move(readyArtwork_->backSrv_);
        backLeftSpineSrv_=std::move(readyArtwork_->backLeftSpineSrv_);
        backRightSpineSrv_=std::move(readyArtwork_->backRightSpineSrv_);
        discSrv_=std::move(readyArtwork_->discSrv_);
        discClearOuterRadius_=readyArtwork_->discClearOuterRadius_;
        traySrv_=std::move(readyArtwork_->traySrv_);
        trayLeftSpineSrv_=std::move(readyArtwork_->trayLeftSpineSrv_);
        trayRightSpineSrv_=std::move(readyArtwork_->trayRightSpineSrv_);
        loadedFrontPath_=std::move(readyArtwork_->loadedFrontPath_);
        loadedBookletPath_=std::move(readyArtwork_->loadedBookletPath_);
        loadedBackPath_=std::move(readyArtwork_->loadedBackPath_);
        loadedDiscPath_=std::move(readyArtwork_->loadedDiscPath_);
        loadedTrayPath_=std::move(readyArtwork_->loadedTrayPath_);
        spectrumPaletteTarget_=readyArtwork_->spectrumPaletteTarget_;
        spectrumMonochromeTarget_=readyArtwork_->spectrumMonochromeTarget_;
        readyArtwork_.reset();
        // Resolve again on the live renderer so a manual tray colour changed
        // while textures were preparing can never be overwritten by stale work.
        RefreshTrayFallbackColor();
        committedArtworkGeneration_=artworkGeneration_;
        artworkCommitRequested_=false;
    }
    if(!readyArtwork_ && !artworkFuture_.valid() &&
        artworkGeneration_!=committedArtworkGeneration_ && artworkGeneration_!=failedArtworkGeneration_) {
        const auto device=device_;
        const auto paths=artworkPaths_;
        const auto artist=fallbackArtist_,album=fallbackAlbum_;
        const double backX=backOffsetXPercent_,backScale=backScalePercent_;
        const bool backCorrection=backColorCorrectionEnabled_;
        const double trayX=trayOffsetXPercent_,trayScale=trayScalePercent_;
        futureArtworkGeneration_=artworkGeneration_;
        artworkFuture_=std::async(std::launch::async,
            [device,paths,artist,album,backX,backScale,backCorrection,trayX,trayScale] {
                SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                struct ComScope { HRESULT result; ~ComScope() { if(SUCCEEDED(result)) CoUninitialize(); } } comScope{com};
                auto prepared=std::make_unique<D3D11PrototypeRenderer>();
                prepared->device_=device;
                prepared->artworkPaths_=paths;
                prepared->fallbackArtist_=artist;
                prepared->fallbackAlbum_=album;
                prepared->backOffsetXPercent_=backX;
                prepared->backScalePercent_=backScale;
                prepared->backColorCorrectionEnabled_=backCorrection;
                prepared->trayOffsetXPercent_=trayX;
                prepared->trayScalePercent_=trayScale;
                prepared->ReloadAlbumTextures();
                return prepared;
            });
    }
}

bool D3D11PrototypeRenderer::UploadGeometry(const std::vector<Vertex>& vertices,const std::vector<uint32_t>& indices,
    std::vector<DrawRange> draws,float radius) {
    if(vertices.empty() || indices.empty() || draws.empty()) { SetErrorText(L"MESH: geometría vacía."); return false; }
    HRESULT hr{};
    D3D11_BUFFER_DESC bd{};
    bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    bd.ByteWidth=UINT(vertices.size()*sizeof(Vertex));
    bd.Usage=D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA init{}; init.pSysMem=vertices.data();
    if(FAILED(hr=device_->CreateBuffer(&bd,&init,&vertexBuffer_))) { SetError(L"CreateBuffer vertex mesh",hr); return false; }
    bd={}; bd.BindFlags=D3D11_BIND_INDEX_BUFFER; bd.ByteWidth=UINT(indices.size()*sizeof(uint32_t)); bd.Usage=D3D11_USAGE_IMMUTABLE;
    init={}; init.pSysMem=indices.data();
    if(FAILED(hr=device_->CreateBuffer(&bd,&init,&indexBuffer_))) { SetError(L"CreateBuffer index mesh",hr); return false; }
    indexCount_=static_cast<UINT>(indices.size());
    draws_=std::move(draws);
    sceneRadius_=std::max(radius,0.5f);
    return true;
}

bool D3D11PrototypeRenderer::LoadCaseMesh() {
    HRSRC res=FindResourceW(g_hInstance,MAKEINTRESOURCEW(IDR_CASE_MIAU_MESH),RT_RCDATA);
    if(!res) { SetErrorText(L"MESH: FindResource(IDR_CASE_MIAU_MESH) falló."); return false; }
    HGLOBAL loaded=LoadResource(g_hInstance,res);
    if(!loaded) { SetErrorText(L"MESH: LoadResource falló."); return false; }
    const DWORD size=SizeofResource(g_hInstance,res);
    const auto* data=static_cast<const uint8_t*>(LockResource(loaded));
    if(!data || size<24) { SetErrorText(L"MESH: recurso vacío o demasiado pequeño."); return false; }
    if(memcmp(data,"MIAUMSH2",8)!=0) { SetErrorText(L"MESH: magic MIAUMSH2 inválido."); return false; }

    uint32_t vertexCount=0,indexCount=0,drawCount=0; float radius=1.25f;
    memcpy(&vertexCount,data+8,4); memcpy(&indexCount,data+12,4); memcpy(&drawCount,data+16,4); memcpy(&radius,data+20,4);
    if(vertexCount==0 || indexCount==0 || drawCount==0 || vertexCount>2000000u || indexCount>6000000u || drawCount>4096u) {
        SetErrorText(L"MESH: encabezado/counts inválidos."); return false;
    }
    const uint64_t vertexBytes=uint64_t(vertexCount)*sizeof(Vertex);
    const uint64_t indexBytes=uint64_t(indexCount)*sizeof(uint32_t);
    const uint64_t drawBytes=uint64_t(drawCount)*52ull;
    const uint64_t needed=24ull+vertexBytes+indexBytes+drawBytes;
    if(needed>size) { SetErrorText(L"MESH: recurso truncado o formato incompatible."); return false; }

    const uint8_t* cursor=data+24;
    std::vector<Vertex> vertices(vertexCount);
    memcpy(vertices.data(),cursor,size_t(vertexBytes)); cursor+=vertexBytes;
    std::vector<uint32_t> indices(indexCount);
    memcpy(indices.data(),cursor,size_t(indexBytes)); cursor+=indexBytes;
    std::vector<DrawRange> draws(drawCount);
    for(uint32_t i=0;i<drawCount;++i) {
        uint32_t start=0,count=0,slot=0,partId=0; float alpha=1.0f,material=0.0f,tint[4]{1,1,1,1},center[3]{0,0,0};
        memcpy(&start,cursor,4); cursor+=4;
        memcpy(&count,cursor,4); cursor+=4;
        memcpy(&slot,cursor,4); cursor+=4;
        memcpy(&alpha,cursor,4); cursor+=4;
        memcpy(&material,cursor,4); cursor+=4;
        memcpy(tint,cursor,16); cursor+=16;
        memcpy(&partId,cursor,4); cursor+=4;
        memcpy(center,cursor,12); cursor+=12;
        if(start>indexCount || count>indexCount-start || slot>9 || partId>6) { SetErrorText(L"MESH: draw range inválido."); return false; }
        draws[i].indexStart=start; draws[i].indexCount=count; draws[i].textureSlot=slot;
        draws[i].alpha=alpha; draws[i].material=material; draws[i].partId=partId;
        for(int j=0;j<4;++j) draws[i].tint[j]=tint[j];
        for(int j=0;j<3;++j) draws[i].center[j]=center[j];
    }

    // Recalculate geometric bounds from indexed vertices. The packed centers in
    // MIAUMSH2 are vertex averages, which can be biased by topology density.
    // For pivots and artwork fitting we need the real bounding-box center.
    for(int pid=0;pid<7;++pid) {
        partValid_[pid]=false;
        for(int k=0;k<3;++k) { partMin_[pid][k]=FLT_MAX; partMax_[pid][k]=-FLT_MAX; partCenter_[pid][k]=0.0f; }
    }
    for(const auto& draw : draws) {
        const UINT pid=draw.partId;
        if(pid<1 || pid>6) continue;
        for(UINT n=0;n<draw.indexCount;++n) {
            const uint32_t vi=indices[draw.indexStart+n];
            if(vi>=vertices.size()) continue;
            const float xyz[3]={vertices[vi].x,vertices[vi].y,vertices[vi].z};
            for(int k=0;k<3;++k) {
                partMin_[pid][k]=std::min(partMin_[pid][k],xyz[k]);
                partMax_[pid][k]=std::max(partMax_[pid][k],xyz[k]);
            }
            partValid_[pid]=true;
        }
    }
    for(int pid=1;pid<=6;++pid) if(partValid_[pid]) {
        for(int k=0;k<3;++k) partCenter_[pid][k]=(partMin_[pid][k]+partMax_[pid][k])*0.5f;
    }
    // Keep the per-draw centers stored by the v0.21 converter. They matter for
    // independently tuning artwork planes (especially tray art) while partCenter_
    // remains the aggregate center used for hinges and whole-part transforms.

    // A small white paper backing sits between the tray and the printed back
    // inlay. The Blender tray has an open centre; without this layer the back
    // cover artwork shows through its hub instead of the paper's reverse side.
    // Keep the backing behind the molded tray so its spokes remain visible.
    if(partValid_[4]) {
        constexpr int segments=40;
        constexpr float backingRadius=0.132f;
        // Keep this paper patch between the rear print and the tray face.
        // Its former fixed z=0.030 sat behind the old back print but protrudes
        // through the newly seated back at z=0.027.
        float backZ=-FLT_MAX,trayZ=-FLT_MAX;
        for(const auto& draw:draws) if(draw.textureSlot==2 || draw.textureSlot==4) {
            for(UINT n=0;n<draw.indexCount;++n) {
                const auto vi=indices[draw.indexStart+n];
                if(vi>=vertices.size()) continue;
                if(draw.textureSlot==2) backZ=std::max(backZ,vertices[vi].z);
                else trayZ=std::max(trayZ,vertices[vi].z);
            }
        }
        const float backingZ=backZ>trayZ && trayZ>-FLT_MAX
            ? (backZ+trayZ)*0.5f : 0.02675f;
        const float cx=partCenter_[4][0],cy=partCenter_[4][1];
        const uint32_t firstVertex=static_cast<uint32_t>(vertices.size());
        const uint32_t firstIndex=static_cast<uint32_t>(indices.size());
        auto addBackingVertex=[&](float x,float y) {
            Vertex v{};
            v.x=x; v.y=y; v.z=backingZ;
            v.nz=-1.0f;
            v.u=0.5f; v.v=0.5f;
            v.r=0.90f; v.g=0.91f; v.b=0.89f; v.a=1.0f;
            vertices.push_back(v);
        };
        addBackingVertex(cx,cy);
        for(int n=0;n<segments;++n) {
            const float angle=XM_2PI*float(n)/float(segments);
            addBackingVertex(cx+backingRadius*std::cos(angle),cy+backingRadius*std::sin(angle));
        }
        for(int n=0;n<segments;++n) {
            indices.push_back(firstVertex);
            indices.push_back(firstVertex+1u+uint32_t(n));
            indices.push_back(firstVertex+1u+uint32_t((n+1)%segments));
        }
        DrawRange backing{};
        backing.indexStart=firstIndex;
        backing.indexCount=segments*3;
        backing.textureSlot=10; // Falls through to the solid white texture.
        // Paper seen through the hub cut-outs sits in the tray's shadow: unlit pure
        // white read as a glowing star against the black tray.
        backing.tint[0]=0.40f; backing.tint[1]=0.41f; backing.tint[2]=0.43f;
        backing.partId=0;
        draws.push_back(backing);
    }

    // v0.21: the Blender-derived mesh already contains a clean folded back panel
    // and two dedicated 3D spine planes, so no runtime geometry replacement is needed.
    return UploadGeometry(vertices,indices,std::move(draws),radius);
}

bool D3D11PrototypeRenderer::CreatePipeline() {
    ComPtr<ID3DBlob> vs,ps,errors;
    HRESULT hr=D3DCompile(kShader,sizeof(kShader)-1,nullptr,nullptr,nullptr,"VSMain","vs_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&vs,&errors);
    if(FAILED(hr)) { SetError(L"D3DCompile VS",hr); return false; }
    hr=D3DCompile(kShader,sizeof(kShader)-1,nullptr,nullptr,nullptr,"PSMain","ps_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&ps,&errors);
    if(FAILED(hr)) { SetError(L"D3DCompile PS",hr); return false; }
    if(FAILED(hr=device_->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertexShader_))) { SetError(L"CreateVertexShader",hr); return false; }
    if(FAILED(hr=device_->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&pixelShader_))) { SetError(L"CreatePixelShader",hr); return false; }
    ComPtr<ID3DBlob> fadeVs,fadePs;
    if(FAILED(hr=D3DCompile(kShader,sizeof(kShader)-1,nullptr,nullptr,nullptr,"FadeVS","vs_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&fadeVs,&errors))) { SetError(L"Compile fade VS",hr); return false; }
    if(FAILED(hr=D3DCompile(kShader,sizeof(kShader)-1,nullptr,nullptr,nullptr,"FadePS","ps_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&fadePs,&errors))) { SetError(L"Compile fade PS",hr); return false; }
    if(FAILED(hr=device_->CreateVertexShader(fadeVs->GetBufferPointer(),fadeVs->GetBufferSize(),nullptr,&fadeVertexShader_))) { SetError(L"Create fade VS",hr); return false; }
    if(FAILED(hr=device_->CreatePixelShader(fadePs->GetBufferPointer(),fadePs->GetBufferSize(),nullptr,&fadePixelShader_))) { SetError(L"Create fade PS",hr); return false; }
    ComPtr<ID3DBlob> backdropPs;
    if(FAILED(hr=D3DCompile(kShader,sizeof(kShader)-1,nullptr,nullptr,nullptr,"BackdropPS","ps_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&backdropPs,&errors))) { SetError(L"Compile backdrop PS",hr); return false; }
    if(FAILED(hr=device_->CreatePixelShader(backdropPs->GetBufferPointer(),backdropPs->GetBufferSize(),nullptr,&backdropPixelShader_))) { SetError(L"Create backdrop PS",hr); return false; }
    D3D11_INPUT_ELEMENT_DESC layout[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,32,D3D11_INPUT_PER_VERTEX_DATA,0}};
    if(FAILED(hr=device_->CreateInputLayout(layout,4,vs->GetBufferPointer(),vs->GetBufferSize(),&inputLayout_))) { SetError(L"CreateInputLayout",hr); return false; }

    D3D11_BUFFER_DESC bd{}; bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER; bd.ByteWidth=(sizeof(Constants)+15u)&~15u;
    bd.Usage=D3D11_USAGE_DYNAMIC; bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    if(FAILED(hr=device_->CreateBuffer(&bd,nullptr,&constantBuffer_))) { SetError(L"CreateBuffer constants",hr); return false; }

    D3D11_RASTERIZER_DESC rd{}; rd.FillMode=D3D11_FILL_SOLID; rd.CullMode=D3D11_CULL_NONE; rd.DepthClipEnable=TRUE;
    if(FAILED(hr=device_->CreateRasterizerState(&rd,&rasterizer_))) { SetError(L"CreateRasterizerState",hr); return false; }

    D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable=TRUE; dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    if(FAILED(hr=device_->CreateDepthStencilState(&dd,&depthOpaque_))) { SetError(L"CreateDepthState opaque",hr); return false; }
    dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    if(FAILED(hr=device_->CreateDepthStencilState(&dd,&depthTransparent_))) { SetError(L"CreateDepthState transparent",hr); return false; }

    D3D11_BLEND_DESC blend{}; blend.RenderTarget[0].BlendEnable=TRUE;
    blend.RenderTarget[0].SrcBlend=D3D11_BLEND_SRC_ALPHA; blend.RenderTarget[0].DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp=D3D11_BLEND_OP_ADD; blend.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA; blend.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    if(FAILED(hr=device_->CreateBlendState(&blend,&blendState_))) { SetError(L"CreateBlendState",hr); return false; }

    // Preserve coverage so spectrum bars cannot leak through opaque case surfaces.
    blend.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED |
        D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    if(FAILED(hr=device_->CreateBlendState(&blend,&fadeBlendState_))) { SetError(L"Create fade blend",hr); return false; }

    D3D11_SAMPLER_DESC sd{};
    sd.Filter=D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy=8;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD=D3D11_FLOAT32_MAX;
    if(FAILED(hr=device_->CreateSamplerState(&sd,&sampler_))) { SetError(L"CreateSamplerState",hr); return false; }

    if(!CreateSolidWhiteTexture()) return false;
    if(!LoadFallbackTextures()) return false;
    if(!LoadPackedTextureResource(IDR_MIAU_TRAY,L"tray",traySrv_)) return false;

    lastError_=L"Cargando jewelcase-miau.miaumesh embebido...";
    if(!LoadCaseMesh()) return false;
    bookletSrv_.Reset();
    artworkTexturesReady_=true;
    return true;
}

bool D3D11PrototypeRenderer::ResizeTargets(int width,int height) {
    if(!device_ || width<=0 || height<=0) return false;
    frozenSceneTexture_.Reset(); frozenSceneValid_=false;
    target_.Reset(); renderTexture_.Reset(); staging_.Reset(); depthView_.Reset(); depthTexture_.Reset();
    msaaTarget_.Reset(); msaaTexture_.Reset();
    D3D11_TEXTURE2D_DESC td{}; td.Width=UINT(width); td.Height=UINT(height); td.MipLevels=1; td.ArraySize=1;
    // GDI's 32-bit DIB already expects BGRA. Render directly in that order so
    // the full frame can be copied row-wise instead of swizzling every pixel.
    td.Format=DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count=1; td.Usage=D3D11_USAGE_DEFAULT; td.BindFlags=D3D11_BIND_RENDER_TARGET;
    HRESULT hr=device_->CreateTexture2D(&td,nullptr,&renderTexture_);
    if(FAILED(hr)) { SetError(L"CreateTexture2D render",hr); return false; }
    hr=device_->CreateRenderTargetView(renderTexture_.Get(),nullptr,&target_);
    if(FAILED(hr)) { SetError(L"CreateRenderTargetView",hr); return false; }
    D3D11_TEXTURE2D_DESC frozen=td; frozen.BindFlags=0;
    hr=device_->CreateTexture2D(&frozen,nullptr,&frozenSceneTexture_);
    if(FAILED(hr)) { SetError(L"Create frozen scene",hr); return false; }
    D3D11_TEXTURE2D_DESC sd=td; sd.Usage=D3D11_USAGE_STAGING; sd.BindFlags=0; sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    hr=device_->CreateTexture2D(&sd,nullptr,&staging_);
    if(FAILED(hr)) { SetError(L"CreateTexture2D staging",hr); return false; }
    // 4x MSAA (mandatory in feature level 10.1+; 10.0 may lack it). "Rendimiento" quality skips it.
    UINT samples=1,colorLevels=0,depthLevels=0;
    if(renderQualityMode_!=0 &&
       SUCCEEDED(device_->CheckMultisampleQualityLevels(td.Format,4,&colorLevels)) && colorLevels &&
       SUCCEEDED(device_->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT,4,&depthLevels)) && depthLevels) {
        td.SampleDesc.Count=4;
        if(SUCCEEDED(device_->CreateTexture2D(&td,nullptr,&msaaTexture_)) &&
           SUCCEEDED(device_->CreateRenderTargetView(msaaTexture_.Get(),nullptr,&msaaTarget_))) samples=4;
        else msaaTexture_.Reset();
    }
    D3D11_TEXTURE2D_DESC depth{}; depth.Width=UINT(width); depth.Height=UINT(height); depth.MipLevels=1; depth.ArraySize=1;
    depth.Format=DXGI_FORMAT_D24_UNORM_S8_UINT; depth.SampleDesc.Count=samples; depth.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    hr=device_->CreateTexture2D(&depth,nullptr,&depthTexture_);
    if(FAILED(hr)) { SetError(L"CreateDepthTexture",hr); return false; }
    hr=device_->CreateDepthStencilView(depthTexture_.Get(),nullptr,&depthView_);
    if(FAILED(hr)) { SetError(L"CreateDepthStencilView",hr); return false; }
    width_=width; height_=height; bgra_.resize(size_t(width)*size_t(height)*4u);
    return true;
}

bool D3D11PrototypeRenderer::CreateDevice(int width,int height) {
    Reset();
    D3D_FEATURE_LEVEL requested[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_10_1,D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL actual{};
    HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,requested,UINT(std::size(requested)),D3D11_SDK_VERSION,&device_,&actual,&context_);
    if(hr==E_INVALIDARG) hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,requested+1,UINT(std::size(requested)-1),D3D11_SDK_VERSION,&device_,&actual,&context_);
    if(FAILED(hr)) { SetError(L"D3D11CreateDevice",hr); Reset(); return false; }
    if(!CreatePipeline()) return false;
    if(!ResizeTargets(width,height)) return false;
    lastError_.clear();
    return true;
}

bool D3D11PrototypeRenderer::EnsureDevice(int width,int height) {
    if(width<=0 || height<=0) { SetErrorText(L"Tamaño de render inválido."); return false; }
    if(!device_) return CreateDevice(width,height);
    if(width_!=width || height_!=height) return ResizeTargets(width,height);
    return true;
}

const wchar_t* D3D11PrototypeRenderer::PartName(UINT partId) {
    switch(partId) {
    case 1: return L"1 BACK SHELL";
    case 2: return L"2 BACK ART";
    case 3: return L"3 BOOKLET / FRONT ART";
    case 4: return L"4 CD";
    case 5: return L"5 CD SUPPORT / TRAY";
    case 6: return L"6 FRONT COVER";
    default: return L"0 UNKNOWN";
    }
}

COLORREF D3D11PrototypeRenderer::PartColor(UINT partId) {
    switch(partId) {
    case 1: return RGB(50,210,230);
    case 2: return RGB(245,150,55);
    case 3: return RGB(245,220,70);
    case 4: return RGB(235,80,205);
    case 5: return RGB(85,220,120);
    case 6: return RGB(90,135,255);
    default: return RGB(220,220,220);
    }
}

XMMATRIX D3D11PrototypeRenderer::SceneModel(double caseAngleDegrees,float lidOpen) const {
    const float radians=float(caseAngleDegrees*XM_PI/180.0);
    lidOpen=std::clamp(lidOpen,0.0f,1.0f);

    // v0.21 Blender model is authored CLOSED and centered. When the lid opens
    // around the left hinge the total assembly grows to the left, so shift the
    // whole scene right proportionally to keep the open jewel case centered.
    const float shellW=partValid_[1]?std::max(0.1f,partMax_[1][0]-partMin_[1][0]):1.42f;
    const float baseCx=partValid_[1]?partCenter_[1][0]:0.0f;
    const float recenterX=baseCx - lidOpen*shellW*0.47f;
    const float aspect = height_>0 ? float(width_)/float(height_) : 1.6f;
    const bool insideView=(currentAction_==ViewAction::Inside);
    const float openShrink=insideView ? 0.22f : 0.15f;
    const float sceneScale=(1.04f-openShrink*lidOpen) *
        (aspect<1.25f ? 0.97f : (aspect>1.95f ? 1.02f : 1.0f));
    const float xOffset=(aspect<1.25f ? -0.01f : -0.035f);
    const float yOffset=0.025f;
    return XMMatrixTranslation(-recenterX,0,0) *
        XMMatrixScaling(sceneScale,sceneScale,sceneScale) *
        XMMatrixRotationY(XM_PI + radians) *
        XMMatrixRotationX(-0.035f) *
        XMMatrixTranslation(xOffset,yOffset,0.0f);
}

XMMATRIX D3D11PrototypeRenderer::PartLocalTransform(UINT partId,double discAngleDegrees,float lidOpen) const {
    lidOpen=std::clamp(lidOpen,0.0f,1.0f);

    if(partId==3 || partId==6) {
        // The Blender asset already contains the real top/bottom hinge pins.
        // Rotate around the line that joins the CENTRE of those pins instead of
        // approximating the hinge from the outer bounding-box edge.  Measured from
        // this exact mesh, the pin axis is about 3.05 mm inboard from the lid edge.
        // Both X and Z matter: using only X makes the lid look detached from the
        // receiver and causes the plastic tabs to slide while opening.
        constexpr float kLidPivotX=-0.67868f;
        constexpr float kLidPivotZ=-0.00395f;
        const float openAngle=lidOpen*XM_PI;
        const XMMATRIX hinge=XMMatrixTranslation(-kLidPivotX,0,-kLidPivotZ) *
            XMMatrixRotationY(openAngle) *
            XMMatrixTranslation(kLidPivotX,0,kLidPivotZ);

        // Front/booklet tuning is applied per DRAW in WorldTransformForDraw,
        // because both artwork planes must remain present at the same time.
        return hinge;
    }

    if(partId==2 && partValid_[2]) {
        // The folded back insert already matches the new Blender shell. Only a
        // UNIFORM user scale and horizontal shift are allowed; the center/back
        // panel and both spines stay one rigid folded paper assembly.
        const float uniform=float(std::clamp(backScalePercent_,50.0,180.0)/100.0);
        const float shellW=partValid_[1]?std::max(0.1f,partMax_[1][0]-partMin_[1][0]):1.42f;
        const float shift=shellW*float(std::clamp(backOffsetXPercent_,-40.0,40.0)/100.0);
        const float cx=partCenter_[2][0], cy=partCenter_[2][1], cz=partCenter_[2][2];
        return XMMatrixTranslation(-cx,-cy,-cz) * XMMatrixScaling(uniform,uniform,uniform) *
            XMMatrixTranslation(cx+shift,cy,cz);
    }

    if(partId==4) {
        float cx=0,cy=0,cz=0;
        if(partValid_[4]) { cx=partCenter_[4][0]; cy=partCenter_[4][1]; cz=partCenter_[4][2]; }
        const float radians=float(discAngleDegrees*XM_PI/180.0);
        // The source Blender CD is already correctly proportional to the case
        // (about 120 mm vs 142x125 mm), so do not apply the old oversized base scale.
        const float discScale=float(std::clamp(discScalePercent_,50.0,180.0)/100.0);
        // The disc has its own viewport. Its local origin must stay at the
        // viewport centre; the old side offset moved it beyond the right edge.
        const float discX = float(std::clamp(discOffsetXPercent_,-40.0,40.0)/100.0)*0.70f;
        return XMMatrixTranslation(-cx,-cy,-cz) * XMMatrixScaling(discScale,discScale,discScale) *
            XMMatrixRotationZ(-radians) *
            XMMatrixTranslation(discX,0.0f,0.0f);
    }
    return XMMatrixIdentity();
}

XMMATRIX D3D11PrototypeRenderer::WorldTransformForDraw(const DrawRange& draw,double caseAngleDegrees,double discAngleDegrees,float lidOpen) const {
    if(draw.partId==4) return PartLocalTransform(draw.partId,discAngleDegrees,lidOpen);

    // Tray artwork is the reverse side of the same folded back inlay. Treat its
    // center + both inner spine tabs as ONE rigid paper assembly so calibration
    // cannot open gaps between the center and folds.
    XMMATRIX local=PartLocalTransform(draw.partId,discAngleDegrees,lidOpen);
    if(draw.partId==3 && partValid_[6]) {
        const bool booklet=(draw.textureSlot==5);
        const double manualScalePercent=booklet?bookletScalePercent_:frontScalePercent_;
        const double manualOffsetPercent=booklet?bookletOffsetXPercent_:frontOffsetXPercent_;
        const float uniform=float(std::clamp(manualScalePercent,50.0,180.0)/100.0);
        const float coverW=std::max(0.1f,partMax_[6][0]-partMin_[6][0]);
        const float shift=coverW*float(std::clamp(manualOffsetPercent,-40.0,40.0)/100.0);
        const float cx=draw.center[0],cy=draw.center[1],cz=draw.center[2];
        const XMMATRIX tune=XMMatrixTranslation(-cx,-cy,-cz) * XMMatrixScaling(uniform,uniform,1.0f) *
            XMMatrixTranslation(cx+shift,cy,cz);
        local=tune*local;
    }
    // Tray paper now follows the same strategy as the corrected back: the fitting
    // and calibration are baked into the split textures (centre + inner flaps), so
    // we do NOT apply an extra world-space scale/shift here. That extra transform
    // was causing the reverse-side insert to drift relative to the molded tray.
    return local * SceneModel(caseAngleDegrees,lidOpen);
}

ID3D11ShaderResourceView* D3D11PrototypeRenderer::TextureForSlot(UINT slot) const {
    if(slot==1 && frontSrv_) return frontSrv_.Get();
    if(slot==5 && bookletSrv_) return bookletSrv_.Get();
    if(slot==2 && backSrv_) return backSrv_.Get();
    if(slot==6 && backLeftSpineSrv_) return backLeftSpineSrv_.Get();
    if(slot==7 && backRightSpineSrv_) return backRightSpineSrv_.Get();
    if(slot==3 && discSrv_) return discSrv_.Get();
    if(slot==4 && traySrv_) return traySrv_.Get();
    if(slot==8 && trayLeftSpineSrv_) return trayLeftSpineSrv_.Get();
    if(slot==9 && trayRightSpineSrv_) return trayRightSpineSrv_.Get();
    return whiteSrv_.Get();
}

// DrawPlayerOverlay / DrawPlayerHub / DrawControls live in Overlay2D.cpp (Direct2D).

void D3D11PrototypeRenderer::DrawPartLabels(HDC dc,int width,int height,double, double, float,
    const XMMATRIX&,const XMMATRIX&) {
    if(!dc) return;
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,RGB(220,225,230));
    HFONT font=CreateFontW(-16,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
    HGDIOBJ oldFont=SelectObject(dc,font);
    RECT r{18,18,std::min(width-18,520),140};
    DrawTextW(dc,L"Preview D3D11 v0.22: Miau (modelada) con arte independiente y lomos 3D.",-1,&r,DT_LEFT|DT_WORDBREAK|DT_NOPREFIX);
    SelectObject(dc,oldFont); DeleteObject(font);
}

void D3D11PrototypeRenderer::DrawTrackFooter(HDC dc,int width,int height,const TrackMetadata* track) {
    if(!dc || width<=0 || height<=0) return;
    const int footer=FooterHeight(height);
    const int stage=height-footer;
    const int titleSize=std::clamp(width/55,13,36);
    const int detailSize=std::max(11,int(titleSize*0.72f));
    HFONT titleFont=CreateFontW(-titleSize,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
    HFONT detailFont=CreateFontW(-detailSize,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
    if(!titleFont || !detailFont) { if(titleFont) DeleteObject(titleFont); if(detailFont) DeleteObject(detailFont); return; }
    HGDIOBJ oldFont=SelectObject(dc,titleFont);
    const int oldMode=SetBkMode(dc,TRANSPARENT);
    auto drawLine=[&](const std::wstring& value,int top,int bottom,COLORREF color) {
        if(value.empty()) return;
        RECT rect{16,top,std::max(17,width-16),bottom};
        SetTextColor(dc,color);
        DrawTextW(dc,value.c_str(),-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    };
    // Progress row: elapsed  [bar]  -remaining, on the footer's bottom edge.
    const bool showProgress=scene_.showProgress && track && !track->file.empty() && progressSeconds_>=0.0 && progressDuration_>0.0;
    const int progressRow=showProgress?std::clamp(int(footer*0.09f),14,30):0;
    if(showProgress) {
        const double at=std::clamp(progressSeconds_,0.0,progressDuration_);
        const auto clock=[](int t) { wchar_t b[16]; swprintf_s(b,L"%d:%02d",t/60,t%60); return std::wstring(b); };
        const int size=std::clamp(progressRow*2/3,10,18);
        HFONT f=CreateFontW(-size,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
        HGDIOBJ previous=f?SelectObject(dc,f):nullptr;
        const int middle=height-progressRow/2-2;
        const int barWidth=std::clamp(width*2/5,120,900);
        const int left=(width-barWidth)/2;
        const int thick=std::max(2,progressRow/7);
        const auto tint=[&](int c) { return int(255.0f*(0.60f+0.40f*std::clamp(spectrumPaletteCurrent_[c],0.0f,1.0f))); };
        RECT track{left,middle-thick/2,left+barWidth,middle-thick/2+thick};
        if(HBRUSH b=CreateSolidBrush(RGB(48,52,62))) { FillRect(dc,&track,b); DeleteObject(b); }
        RECT done=track; done.right=left+int(barWidth*(at/progressDuration_));
        if(HBRUSH b=CreateSolidBrush(RGB(tint(0),tint(1),tint(2)))) { FillRect(dc,&done,b); DeleteObject(b); }
        SetTextColor(dc,RGB(138,146,160));
        RECT l{0,middle-size,left-10,middle+size}, r{left+barWidth+10,middle-size,width,middle+size};
        // Whole seconds from one tick, so both sides change on the same frame.
        const int whole=int(at), total=int(progressDuration_+0.5);
        const auto elapsed=clock(whole), remaining=L"-"+clock(std::max(0,total-whole));
        DrawTextW(dc,elapsed.c_str(),-1,&l,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        DrawTextW(dc,remaining.c_str(),-1,&r,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        if(previous) SelectObject(dc,previous);
        if(f) DeleteObject(f);
    }
    const int textBottom=height-progressRow;
    const int textFooter=footer-progressRow;
    if(track && !track->file.empty()) {
        const std::wstring title=track->title.empty()?track->file.stem().wstring():track->title;
        std::wstring year;
        auto findYear=[&](const std::wstring& text) {
            for(size_t i=0;i+4<=text.size();++i) {
                const auto value=text.substr(i,4);
                if(value[0]>=L'1' && value[0]<=L'2' &&
                    std::all_of(value.begin(),value.end(),[](wchar_t c){return c>=L'0'&&c<=L'9';})) return value;
            }
            return std::wstring{};
        };
        year=findYear(track->date);
        if(year.empty()) year=findYear(track->file.parent_path().filename().wstring());
        std::wstring albumYear=track->album;
        if(!year.empty() && albumYear.find(year)==std::wstring::npos) {
            if(!albumYear.empty()) albumYear+=L"  \u00b7  ";
            albumYear+=year;
        }
        if(lyricsRoom>0.5f) {
            const auto y=[&](float part) { return stage+int(textFooter*part); };
            const auto font=[&](int size,int weight) { return CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI"); };
            // Draws one line, shrinking the text until it fits instead of cutting it.
            const auto fitted=[&](const std::wstring& text,int size,int weight,int middle,COLORREF color) {
                HFONT f=font(size,weight);
                if(!f) return;
                HGDIOBJ previous=SelectObject(dc,f);
                SIZE extent{};
                const int room=std::max(80,width*9/10);
                if(GetTextExtentPoint32W(dc,text.c_str(),int(text.size()),&extent) && extent.cx>room) {
                    if(HFONT smaller=font(std::max(11,size*room/int(extent.cx)),weight)) {
                        SelectObject(dc,smaller);
                        DeleteObject(f);
                        f=smaller;
                    }
                }
                drawLine(text,middle-size,middle+size,color);
                SelectObject(dc,previous);
                DeleteObject(f);
            };
            const auto mix=[](COLORREF from,COLORREF to,float t) {
                const auto c=[t](int f,int g) { return int(f+(g-f)*t); };
                return RGB(c(GetRValue(from),GetRValue(to)),c(GetGValue(from),GetGValue(to)),c(GetBValue(from),GetBValue(to)));
            };
            const COLORREF past=RGB(84,89,102),coming=RGB(128,134,150);
            const auto tint=[&](int c) { return 255.0f*(0.60f+0.40f*std::clamp(spectrumPaletteCurrent_[c],0.0f,1.0f)); };
            const COLORREF bright=RGB(int(tint(0)),int(tint(1)),int(tint(2)));
            const float t=SmoothStep(0.0f,1.0f,lyricFade_);
            const int slide=int(footer*0.17f*(1.0f-t)); // the lines roll up one row when the lyric advances
            const int minor=std::clamp(int(footer*0.072f),11,26),big=std::clamp(int(footer*0.13f),17,50);
            if(!lyricCurrent_.empty()) {
                fitted(lyricPrevious_,minor,FW_NORMAL,y(0.11f)+slide,mix(bright,past,t));
                fitted(lyricCurrent_,minor+int((big-minor)*t),FW_SEMIBOLD,y(0.30f)+slide,mix(coming,bright,t));
                fitted(lyricNext_,minor,FW_NORMAL,y(0.49f)+slide/2,mix(RGB(20,21,26),coming,t));
            }
            std::wstring credits=track->artist;
            if(!albumYear.empty()) credits+=(credits.empty()?L"":L"  \u00b7  ")+albumYear;
            if(scene_.showInfo) {
                fitted(title,std::clamp(int(footer*0.078f),12,28),FW_SEMIBOLD,y(0.74f),RGB(214,219,228));
                fitted(credits,std::clamp(int(footer*0.06f),11,21),FW_NORMAL,y(0.87f),RGB(138,146,160));
            }
            SetBkMode(dc,oldMode);
            SelectObject(dc,oldFont);
            DeleteObject(detailFont); DeleteObject(titleFont);
            return;
        }
        if(scene_.showInfo) {
            drawLine(title,stage+4,stage+int(textFooter*0.38f),RGB(238,240,244));
            SelectObject(dc,detailFont);
            drawLine(albumYear,stage+int(textFooter*0.38f),stage+int(textFooter*0.68f),RGB(167,175,190));
            drawLine(track->artist,stage+int(textFooter*0.68f),textBottom-3,RGB(167,175,190));
        }
    } else {
        drawLine(Tr(L"Esperando música · reproduce algo en Spotify, AIMP o el navegador"),stage,height,RGB(195,200,210));
    }
    SetBkMode(dc,oldMode);
    SelectObject(dc,oldFont);
    DeleteObject(detailFont); DeleteObject(titleFont);
}

void D3D11PrototypeRenderer::SetSpectrum(const TAIMPVisualData* data,double dt) {
    const float step=float(std::clamp(dt,0.0,0.10));
    for(size_t channel=0;channel<spectrumPaletteCurrent_.size();++channel)
        spectrumPaletteCurrent_[channel]+=(spectrumPaletteTarget_[channel]-spectrumPaletteCurrent_[channel])*
            std::min(1.0f,step*1.5f);
    spectrumMonochromeCurrent_+=(spectrumMonochromeTarget_-spectrumMonochromeCurrent_)*
        std::min(1.0f,step*1.5f);
    float waveformEnergy=0.0f,waveformPeak=0.0f;
    for(size_t point=0;point<waveformSamples_.size();++point) {
        float strongest=0.0f;
        if(data) for(size_t n=point*4;n<point*4+4;++n) {
            const float left=data->WaveForm[0][n],right=data->WaveForm[1][n];
            if(!std::isfinite(left) || !std::isfinite(right)) continue;
            const float sample=std::clamp((left+right)*0.5f,-8.0f,8.0f);
            if(std::abs(sample)>std::abs(strongest)) strongest=sample;
            waveformEnergy+=sample*sample;
            waveformPeak=std::max(waveformPeak,std::abs(sample));
        }
        waveformSamples_[point]=strongest;
    }
    const float waveformRms=std::sqrt(waveformEnergy/float(AIMP_VISUAL_WAVEFORM_MAX));
    const float pulse=std::clamp((waveformRms-waveformEnvelope_)/
        (waveformEnvelope_+0.04f),-0.45f,0.75f);
    waveformEnvelope_+=(waveformRms-waveformEnvelope_)*std::min(1.0f,step*1.8f);
    const float desiredWaveformGain=std::clamp(0.72f/(waveformPeak+0.025f),0.5f,8.0f);
    waveformDisplayGain_+=(desiredWaveformGain-waveformDisplayGain_)*
        std::min(1.0f,step*(desiredWaveformGain<waveformDisplayGain_?12.0f:1.5f));

    std::array<float,64> bands{};
    const auto count=spectrumBars_.size();
    for(size_t bar=0;bar<count;++bar) {
        const float lo=std::pow(float(bar)/float(spectrumBars_.size()),1.65f);
        const float hi=std::pow(float(bar+1)/float(spectrumBars_.size()),1.65f);
        const int first=std::clamp(int(lo*255.0f),0,255);
        const int last=std::clamp(int(hi*255.0f),first+1,256);
        float energySquared=0.0f;
        if(data) for(int bin=first;bin<last;++bin) {
            const float sample=0.5f*(data->Spectrum[0][bin]+data->Spectrum[1][bin]);
            if(std::isfinite(sample)) {
                const float bounded=std::clamp(sample,0.0f,32.0f);
                energySquared+=bounded*bounded;
            }
        }
        const float energy=std::sqrt(energySquared/float(last-first));
        bands[bar]=std::log1p(4.0f*energy);
    }
    auto orderedBands=bands;
    std::sort(orderedBands.begin(),orderedBands.begin()+count);
    const float desiredReference=std::max(0.025f,orderedBands[count*3/4]);
    spectrumReference_+=(desiredReference-spectrumReference_)*
        std::min(1.0f,step*(desiredReference>spectrumReference_?4.5f:0.7f));
    for(size_t bar=0;bar<spectrumBars_.size();++bar) {
        // Soft compression retains headroom even in a mastered, dense passage;
        // the slow reference follows overall loudness without pinning every bar.
        const float normalized=bands[bar]/(bands[bar]+spectrumReference_*0.85f+0.025f);
        const float target=std::clamp(0.86f*normalized*(1.0f+0.16f*pulse)*scene_.sensitivity/100.0f,0.0f,1.0f);
        const float speed=(target>spectrumBars_[bar]?16.0f:9.0f)*(1.8f-0.016f*scene_.smoothing);
        spectrumBars_[bar]+=(target-spectrumBars_[bar])*std::min(1.0f,step*speed);
    }
}

void D3D11PrototypeRenderer::PaintSpectrumBackground() {
    if(width_<100 || height_<100 || bgra_.empty() || backgroundVisualizerMode_==3) return;
    const RECT& caseArea=spectrumMasks_[0];
    // The whole stage, behind both models: their coverage (alpha) keeps the bars behind them.
    const int left=0,right=width_;
    const int topLimit=std::clamp(int(caseArea.top),0,height_);
    const int bottom=std::clamp(int(caseArea.bottom),topLimit,height_);
    if(right-left<int(spectrumBars_.size()) || bottom-topLimit<40) return;
    auto paintPixel=[&](int x,int y,int red,int green,int blue,float barCoverage=1.0f) {
        if(x<left || x>=right || y<topLimit || y>=bottom) return;
        uint8_t* pixel=bgra_.data()+(size_t(y)*size_t(width_)+size_t(x))*4u;
        // D3D blended the case against sceneClear while leaving coverage in
        // alpha. Replace only that clear background contribution with the
        // spectrum, so bars show through clear plastic but never through art.
        const float transmission=(1.0f-float(pixel[3])/255.0f)*barCoverage;
        if(transmission<=0.0f) return;
        constexpr int clear[3]={9,11,14}; // sceneClear in BGRA, rounded to bytes
        const int bar[3]={blue,green,red};
        for(int channel=0;channel<3;++channel)
            pixel[channel]=uint8_t(std::clamp(int(std::lround(
                float(pixel[channel])+float(bar[channel]-clear[channel])*transmission)),0,255));
        // This buffer is copied with SRCCOPY; alpha is only a coverage mask
        // for composing the spectrum and is no longer needed afterwards.
    };
    if(backgroundVisualizerMode_==2) {
        const int center=topLimit+int((bottom-topLimit)*0.61f);
        const float amplitude=float(bottom-topLimit)*0.30f;
        const int count=int(waveformSamples_.size());
        for(int point=1;point<count;++point) {
            const int x0=left+(point-1)*(right-left-1)/(count-1);
            const int x1=left+point*(right-left-1)/(count-1);
            const int y0=center-int(std::clamp(waveformSamples_[point-1]*waveformDisplayGain_,-1.0f,1.0f)*amplitude);
            const int y1=center-int(std::clamp(waveformSamples_[point]*waveformDisplayGain_,-1.0f,1.0f)*amplitude);
            const float colorBlend=float(point)/float(count-1);
            auto channel=[&](int component) {
                const float color=spectrumPaletteCurrent_[component]*(1.0f-colorBlend)+
                    spectrumPaletteCurrent_[component+3]*colorBlend;
                return std::clamp(int((0.045f+color*0.90f)*255.0f),0,255);
            };
            const int red=channel(0),green=channel(1),blue=channel(2);
            const int steps=std::max(1,std::max(std::abs(x1-x0),std::abs(y1-y0)));
            for(int step=0;step<=steps;++step) {
                const int x=x0+(x1-x0)*step/steps;
                const int y=y0+(y1-y0)*step/steps;
                paintPixel(x,y,red,green,blue);
                paintPixel(x,y+1,red,green,blue);
            }
        }
        return;
    }
    const bool mirrored=backgroundVisualizerMode_==1;
    const int baseline=topLimit+int((bottom-topLimit)*(mirrored?0.58f:0.88f));
    const int maximumHeight=std::max(12,int((bottom-topLimit)*(mirrored?0.30f:0.38f)*scene_.barHeight/100.0f));
    const float cell=float(right-left)/float(spectrumBars_.size());
    const int barWidth=std::max(1,int(cell*(100-scene_.barGap)/100.0f));
    const int fixed[]{GetRValue(scene_.barColor),GetGValue(scene_.barColor),GetBValue(scene_.barColor)};
    for(size_t bar=0;bar<spectrumBars_.size();++bar) {
        const float level=spectrumBars_[bar];
        if(level<0.015f) continue;
        const int x0=left+int(float(bar)*cell+(cell-float(barWidth))*0.5f);
        const int x1=std::min(right,x0+barWidth);
        const int top=std::max(topLimit,baseline-int(maximumHeight*level));
        const int barBottom=mirrored?std::min(bottom,baseline+int(maximumHeight*level)):baseline;
        const float horizontal=float(bar)/float(spectrumBars_.size()-1);
        for(int y=top-3;y<barBottom+3;++y) {
            if(y<topLimit || y>=bottom) continue;
            const float vertical=float(std::abs(baseline-y))/float(std::max(1,baseline-top));
            const float colorBlend=std::clamp(0.22f+0.42f*horizontal+0.30f*vertical,0.0f,1.0f);
            const float blend=colorBlend*(1.0f-spectrumMonochromeCurrent_)+
                (1.0f-vertical)*spectrumMonochromeCurrent_;
            const float brightness=(0.42f+0.34f*vertical)*(1.0f-spectrumMonochromeCurrent_)+
                (0.62f+0.42f*vertical)*spectrumMonochromeCurrent_;
            auto channel=[&](int component) {
                if(scene_.fixedColor) return std::clamp(int(fixed[component]*brightness),0,255);
                const float color=spectrumPaletteCurrent_[component]*(1.0f-blend)+
                    spectrumPaletteCurrent_[component+3]*blend;
                return std::clamp(int((0.035f+color*brightness)*255.0f),0,255);
            };
            const int blue=channel(2),green=channel(1),red=channel(0);
            for(int x=x0-3;x<x1+3;++x) {
                const uint8_t* pixel=bgra_.data()+(size_t(y)*size_t(width_)+size_t(std::clamp(x,0,width_-1)))*4u;
                const bool throughPlastic=pixel[3]>0 && pixel[3]<255;
                if(!throughPlastic && (x<x0 || x>=x1 || y<top || y>=barBottom)) continue;
                const float softX=std::clamp((float(x)-float(x0)+3.0f)/3.0f,0.0f,1.0f)*
                                  std::clamp((float(x1)-float(x)+2.0f)/3.0f,0.0f,1.0f);
                const float softY=std::clamp((float(y)-float(top)+3.0f)/3.0f,0.0f,1.0f)*
                                  std::clamp((float(barBottom)-float(y)+2.0f)/3.0f,0.0f,1.0f);
                paintPixel(x,y,red,green,blue,throughPlastic ? softX*softY : 1.0f);
            }
        }
    }
}

bool D3D11PrototypeRenderer::CopyToHdc(HDC dc,int width,int height) {
    if(!dc || !staging_) { SetErrorText(L"HDC o staging texture inválidos."); return false; }
    context_->CopyResource(staging_.Get(),renderTexture_.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr=context_->Map(staging_.Get(),0,D3D11_MAP_READ,0,&mapped);
    if(FAILED(hr)) { SetError(L"Map staging",hr); return false; }
    BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth=width_; bmi.bmiHeader.biHeight=-height_;
    bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
    // With no spectrum to paint, blit straight from the mapped texture: no full-frame copy.
    const bool spectrumVisible=backgroundVisualizerMode_==2 || (backgroundVisualizerMode_!=3 &&
        std::any_of(spectrumBars_.begin(),spectrumBars_.end(),[](float level){return level>=0.015f;}));
    if(!spectrumVisible && mapped.RowPitch%4u==0) {
        bmi.bmiHeader.biWidth=LONG(mapped.RowPitch/4u);
        const int copied=StretchDIBits(dc,0,0,width,height,0,0,width_,height_,mapped.pData,&bmi,DIB_RGB_COLORS,SRCCOPY);
        context_->Unmap(staging_.Get(),0);
        if(copied==GDI_ERROR) { SetErrorText(L"StretchDIBits falló al copiar el frame D3D."); return false; }
        return true;
    }
    for(int y=0;y<height_;++y) {
        const uint8_t* src=static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch;
        uint8_t* dst=bgra_.data()+size_t(y)*size_t(width_)*4u;
        memcpy(dst,src,size_t(width_)*4u);
    }
    context_->Unmap(staging_.Get(),0);
    PaintSpectrumBackground();
    const int result=StretchDIBits(dc,0,0,width,height,0,0,width_,height_,bgra_.data(),&bmi,DIB_RGB_COLORS,SRCCOPY);
    if(result==GDI_ERROR) { SetErrorText(L"StretchDIBits falló al copiar el frame D3D al HDC de AIMP."); return false; }
    return true;
}

bool D3D11PrototypeRenderer::Render(HDC dc,int width,int height,double caseAngleDegrees,double discAngleDegrees,float lidOpen,ViewAction activeAction,bool active,bool canInspectInside,bool diagnosticLabels,float transitionDiscDock,float sceneOpacity,const std::wstring& artworkStatus,const TrackMetadata* track) {
    currentAction_=activeAction;
    static const auto lightClockStart=std::chrono::steady_clock::now();
    const float lightTime=std::chrono::duration<float>(
        std::chrono::steady_clock::now()-lightClockStart).count();
    const float renderScale=renderQualityMode_==0?0.70f:(renderQualityMode_==1?0.85f:1.0f);
    const int renderW=std::max(1,int(std::lround(width*renderScale)));
    const int renderH=std::max(1,int(std::lround(height*renderScale)));
    if(!EnsureDevice(renderW,renderH)) return false;
    PumpArtwork();
    const float artworkFadeElapsed=std::chrono::duration<float>(std::chrono::steady_clock::now()-artworkFadeStart_).count();
    const float oldArtworkWeight=previousArtwork_[1] ? 1.0f-SmoothStep(0.0f,0.4f,artworkFadeElapsed) : 0.0f;
    if(oldArtworkWeight<=0.0f) previousArtwork_={};
    const float clear[4]={0.035f,0.042f,0.055f,0.0f};
    ID3D11RenderTargetView* sceneTarget=msaaTarget_ ? msaaTarget_.Get() : target_.Get();
    context_->OMSetRenderTargets(1,&sceneTarget,depthView_.Get());
    context_->ClearRenderTargetView(sceneTarget,clear);
    context_->ClearDepthStencilView(depthView_.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1.0f,0);
    context_->RSSetState(rasterizer_.Get());
    const float blendFactor[4]={0,0,0,0};
    context_->OMSetBlendState(blendState_.Get(),blendFactor,0xFFFFFFFFu);

    const bool transitionDockActive=scene_.showCase && scene_.showDisc && transitionDiscDock>=0.0f;
    if(!scene_.showCase) lidOpen=0.0f;
    const float dock=std::clamp(transitionDiscDock,0.0f,1.0f);
    const float sx=float(renderW)/float(std::max(1,width));
    const float sy=float(renderH)/float(std::max(1,height));
    auto scaleRect=[&](ViewportRect r)->ViewportRect {
        return {int(std::lround(r.x*sx)),int(std::lround(r.y*sy)),
            std::max(1,int(std::lround(r.w*sx))),std::max(1,int(std::lround(r.h*sy)))};
    };
    const SceneViewports fullLayout=ComputeViewports(width,height,lidOpen,transitionDiscDock);
    SceneViewports layout{scaleRect(fullLayout.caseRect),scaleRect(fullLayout.discRect)};
    if(!scene_.showCase || !scene_.showDisc) {
        const ViewportRect centered=scaleRect({12,12,std::max(1,width-24),std::max(1,height-FooterHeight(height)-28)});
        layout.caseRect=layout.discRect=centered;
    }
    // The player is stationary even while the case viewport makes room for it.
    // Its centre is also the CD's final target, so the end of the animation
    // matches the first resting frame without a position or scale jump.
    const ViewportRect playerRect=transitionDockActive
        ? scaleRect(ComputeViewports(width,height,0.0f,0.0f).discRect)
        : layout.discRect;
    // Manual Open/Inside still fades the separate CD as before. During a track
    // transition the docked CD is part of the case scene and remains inside it.
    const float discFade=transitionDockActive ? 1.0f :
        (1.0f-SmoothStep(0.12f,0.72f,std::clamp(lidOpen,0.0f,1.0f)));
    const float discVisibility=scene_.showDisc?discFade:0.0f;
    const bool discInCase=transitionDockActive && dock>=0.995f && partValid_[4];
    ViewportRect discRenderRect=layout.discRect;
    XMMATRIX caseView=XMMatrixIdentity(),caseProj=XMMatrixIdentity();
    if(freezeOutgoingScene_ && frozenSceneValid_ && !diagnosticLabels) {
        context_->CopyResource(renderTexture_.Get(),frozenSceneTexture_.Get());
    } else {
    {
        Constants bc{};
        for(int c=0;c<3;++c) bc.tint[c]=spectrumPaletteCurrent_[c];
        bc.trayBounds[0]=float(layout.caseRect.x)+float(layout.caseRect.w)*0.5f;
        bc.trayBounds[1]=float(layout.caseRect.y)+float(layout.caseRect.h)*0.5f;
        bc.trayBounds[2]=std::max(1.0f,float(layout.caseRect.h)*0.80f);
        D3D11_MAPPED_SUBRESOURCE bmapped{};
        if(FAILED(context_->Map(constantBuffer_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&bmapped))) return false;
        memcpy(bmapped.pData,&bc,sizeof(bc));
        context_->Unmap(constantBuffer_.Get(),0);
        D3D11_VIEWPORT full{0.0f,0.0f,float(renderW),float(renderH),0.0f,1.0f};
        context_->RSSetViewports(1,&full);
        context_->IASetInputLayout(nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(fadeVertexShader_.Get(),nullptr,0);
        context_->PSSetShader(backdropPixelShader_.Get(),nullptr,0);
        context_->PSSetConstantBuffers(0,1,constantBuffer_.GetAddressOf());
        context_->OMSetDepthStencilState(depthTransparent_.Get(),0);
        // This blend leaves alpha alone: it is the spectrum's coverage mask.
        context_->OMSetBlendState(fadeBlendState_.Get(),blendFactor,0xFFFFFFFFu);
        context_->Draw(3,0);
        context_->OMSetBlendState(blendState_.Get(),blendFactor,0xFFFFFFFFu);
    }
    UINT stride=sizeof(Vertex),offset=0; ID3D11Buffer* vb=vertexBuffer_.Get();
    context_->IASetInputLayout(inputLayout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetVertexBuffers(0,1,&vb,&stride,&offset);
    context_->IASetIndexBuffer(indexBuffer_.Get(),DXGI_FORMAT_R32_UINT,0);
    context_->VSSetShader(vertexShader_.Get(),nullptr,0);
    context_->PSSetShader(pixelShader_.Get(),nullptr,0);
    context_->PSSetSamplers(0,1,sampler_.GetAddressOf());

    auto drawViewport=[&](const ViewportRect& rect,const XMMATRIX& view,const XMMATRIX& proj,bool drawCase,bool drawDisc)->bool {
        if(rect.w<=2 || rect.h<=2) return true;
        D3D11_VIEWPORT vp{float(rect.x),float(rect.y),float(rect.w),float(rect.h),0.0f,1.0f};
        context_->RSSetViewports(1,&vp);
        auto drawPass=[&](bool transparent,bool discOnly)->bool {
            const bool trayHasArtwork=!loadedTrayPath_.empty();
            for(const auto& draw:draws_) {
                if((draw.partId==4)!=discOnly) continue;
                if(draw.partId==0 && trayHasArtwork) continue;
                if(draw.partId==1 && draw.material>0.5f && draw.material<1.5f && !backShellEnabled_) continue;
                if(draw.partId==4) {
                    if(!drawDisc) continue;
                } else {
                    if(!drawCase) continue;
                }
                float material=draw.material;
                float alpha=draw.alpha;
                UINT textureSlot=draw.textureSlot;
                float tint0=draw.tint[0], tint1=draw.tint[1], tint2=draw.tint[2], tint3=draw.tint[3];
                if(draw.partId==4 && material>0.5f && material<1.5f) {
                    textureSlot=3;
                    alpha=0.40f*discVisibility;
                    tint0=1.0f; tint1=1.0f; tint2=1.0f; tint3=1.0f;
                }
                if(draw.partId==4 && !(material>0.5f && material<1.5f)) {
                    alpha*=discVisibility;
                }
                const bool opticallyClearShell=(draw.partId==1 || draw.partId==6) &&
                    material>0.5f && material<1.5f;
                if(alpha<=0.001f && !opticallyClearShell) continue;
                if(draw.partId==3) {
                    // Front and booklet are two physical sides of the lid insert.
                    // Never switch either texture on/off from UI state: depth and the
                    // actual lid geometry decide which side is visible during animation.
                    textureSlot=draw.textureSlot;
                    tint0=1.0f; tint1=1.0f; tint2=1.0f; tint3=1.0f;
                }
                if(draw.partId==2) {
                    tint0=1.0f; tint1=1.0f; tint2=1.0f; tint3=1.0f;
                }
                if((draw.partId==1 || draw.partId==6) && material>0.5f && material<1.5f) {
                    // The broad front/back shell faces are optically clear. Their
                    // physical presence now comes from real geometry edges,
                    // grazing-angle Fresnel and reflections instead of a grey film
                    // over the printed artwork.
                    alpha=0.0f;
                    // The rear shell needs its own optical treatment: the
                    // printed back must stay clean beneath the clear plastic.
                    tint3=draw.partId==1 ? 0.0f : 1.0f;
                }
                if(draw.partId==5) {
                    const bool artworkPlane=((draw.textureSlot==4 || draw.textureSlot==8 || draw.textureSlot==9) && draw.material<0.5f);
                    if(trayHasArtwork) {
                        if(artworkPlane) {
                            if(transparent) continue;
                            // Keep each center/spine slot so every folded section uses
                            // its own exact crop from tray/back reverse-side artwork.
                            material=0.0f; alpha=1.0f;
                            tint0=tint1=tint2=tint3=1.0f;
                        } else {
                            if(!transparent) continue;
                            textureSlot=0; material=1.25f; alpha=0.38f;
                            tint0=0.92f; tint1=0.97f; tint2=1.0f; tint3=1.0f;
                        }
                    } else {
                        // No tray scan: hide ALL reverse-side paper surfaces and use the
                        // real molded Blender tray as fully opaque matte coloured plastic.
                        if(artworkPlane) continue;
                        if(transparent) continue;
                        textureSlot=0; material=4.0f; alpha=1.0f;
                        tint0=trayFallbackColor_[0]; tint1=trayFallbackColor_[1];
                        tint2=trayFallbackColor_[2]; tint3=draw.tint[3]<0.9f ? 0.5f : 1.0f; // 0.5 = hinge bar: ribbed
                    }
                }
                const bool discSurface=draw.partId==4 && material>1.5f;
                const bool isTransparent=(material>0.5f && material<1.5f) || discSurface;
                if(isTransparent!=transparent) continue;
                XMMATRIX model=WorldTransformForDraw(draw,caseAngleDegrees,discAngleDegrees,lidOpen);
                if(draw.partId==4 && drawCase) {
                    // Keep the mesh at its authored tray position. The lid, tray
                    // and CD then share a camera and depth buffer: the closed lid
                    // hides the CD naturally until it opens.
                    const float cx=partCenter_[4][0],cy=partCenter_[4][1],cz=partCenter_[4][2];
                    const float discScale=float(std::clamp(discScalePercent_,50.0,180.0)/100.0);
                    const float radians=float(discAngleDegrees*XM_PI/180.0);
                    model=XMMatrixTranslation(-cx,-cy,-cz) *
                        XMMatrixScaling(discScale,discScale,discScale) *
                        XMMatrixRotationZ(-radians) * XMMatrixTranslation(cx,cy,cz) *
                        SceneModel(caseAngleDegrees,lidOpen);
                } else if(draw.partId==4 && transitionDockActive) {
                    // The user's side-player offset only grows as the disc leaves
                    // the tray, so the two render paths meet at the same centre.
                    const float sideOffset=float(std::clamp(discOffsetXPercent_,-40.0,40.0)/100.0)*0.70f;
                    model=model*XMMatrixTranslation(-sideOffset*dock,0.0f,0.0f);
                }
                Constants constants{};
                StoreRowMajor(constants.model,model);
                StoreRowMajor(constants.mvp,model*view*proj);
                constants.light[0]=-0.36f; constants.light[1]=-0.48f; constants.light[2]=-0.80f; constants.light[3]=0;
                XMFLOAT4 cam{}; XMStoreFloat4(&cam,XMMatrixInverse(nullptr,view).r[3]); memcpy(constants.camera,&cam,sizeof(cam));
                constants.tint[0]=tint0; constants.tint[1]=tint1; constants.tint[2]=tint2; constants.tint[3]=tint3;
                constants.params[0]=material; constants.params[1]=alpha; constants.params[2]=float(textureSlot); constants.params[3]=1.0f; // Fade the composed scene once, after all geometry.
                constants.details[0]=partCenter_[4][0]; constants.details[1]=partCenter_[4][1];
                ID3D11ShaderResourceView* previous=textureSlot<previousArtwork_.size() ? previousArtwork_[textureSlot].Get() : nullptr;
                constants.details[2]=previous ? oldArtworkWeight : 0.0f;
                constants.details[3]=draw.partId==4 ? (discRainbowEnabled_?0.0f:-1.0f) : 1.0f;
                constants.finish[0]=float(plasticPresence_)/100.0f;
                constants.finish[1]=float(caseReflections_)/100.0f;
                constants.finish[2]=float(caseLight_)/100.0f;
                // Keep material effects alive in all fixed views. Front/Back/
                // Open/Inside should preserve the same plastic/reflection look
                // instead of flattening the case while the view is paused.
                constants.finish[3]=1.0f;
                const UINT boundsPart=(draw.partId==1 || draw.partId==6) ? draw.partId : 5;
                constants.trayBounds[0]=partMin_[boundsPart][0];
                constants.trayBounds[1]=partMin_[boundsPart][1];
                constants.trayBounds[2]=partMax_[boundsPart][0];
                constants.trayBounds[3]=partMax_[boundsPart][1];
                constants.backFinish[0]=backPlasticFilmEnabled_ ? 1.0f : 0.0f;
                constants.backFinish[1]=backReflectionsEnabled_ ? 1.0f : 0.0f;
                constants.backFinish[2]=partCenter_[4][2];
                constants.backFinish[3]=lightTime;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                HRESULT hr=context_->Map(constantBuffer_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped);
                if(FAILED(hr)) { SetError(L"Map constants",hr); return false; }
                memcpy(mapped.pData,&constants,sizeof(constants));
                context_->Unmap(constantBuffer_.Get(),0);
                context_->VSSetConstantBuffers(0,1,constantBuffer_.GetAddressOf());
                context_->PSSetConstantBuffers(0,1,constantBuffer_.GetAddressOf());
                // The label blends over the opaque tray, but keeps its own
                // depth so rear CD triangles cannot show through its clear hub.
                context_->OMSetDepthStencilState((transparent && !discSurface)
                    ? depthTransparent_.Get() : depthOpaque_.Get(),0);
                ID3D11ShaderResourceView* textures[]={TextureForSlot(textureSlot),previous};
                context_->PSSetShaderResources(0,2,textures);
                context_->DrawIndexed(draw.indexCount,draw.indexStart,0);
            }
            return true;
        };
        return drawPass(false,false) && drawPass(true,true) && drawPass(true,false);
    };

    const float caseAspect=float(std::max(1,layout.caseRect.w))/float(std::max(1,layout.caseRect.h));
    const bool insideView=(activeAction==ViewAction::Inside && lidOpen>0.70f);
    const float openAmount=std::clamp(lidOpen,0.0f,1.0f);
    const float shellW=partValid_[1]?std::max(0.1f,partMax_[1][0]-partMin_[1][0]):1.42f;
    const float shellH=partValid_[1]?std::max(0.1f,partMax_[1][1]-partMin_[1][1]):1.26f;
    const float fovDeg=caseAspect<1.0f?29.0f:25.0f;
    const float tanHalf=std::tan(XMConvertToRadians(fovDeg)*0.5f);
    const float sceneScale=(1.04f-(insideView?0.22f:0.15f)*openAmount) *
        (caseAspect<1.25f ? 0.97f : (caseAspect>1.95f ? 1.02f : 1.0f));
    // Closed half-width = W/2; fully open half-width ~= W because lid + base sit
    // side-by-side. Fit both width and height to the actual viewport aspect.
    const float halfW=shellW*(0.5f+0.5f*openAmount)*sceneScale;
    const float halfH=shellH*0.5f*sceneScale;
    const float fitByHeight=halfH/std::max(0.05f,tanHalf);
    const float fitByWidth=halfW/std::max(0.05f,tanHalf*caseAspect);
    // At ~90 degrees the lid projects toward the camera by almost one case width.
    // Add that depth excursion so opening never clips or suddenly fills the frame.
    const float lidTowardCamera=shellW*0.88f*std::abs(std::sin(openAmount*XM_PI));
    // An edge-on jewel case has plastic lips slightly beyond the printed spine.
    // Leave extra framing at that angle so the top and bottom rims stay visible.
    const float sideView=std::abs(std::sin(float(caseAngleDegrees)*XM_PI/180.0f));
    const float caseDistance=std::max(fitByHeight,fitByWidth)*(1.12f+0.13f*sideView) + lidTowardCamera + 0.30f;
    const XMVECTOR caseCam=XMVectorSet(0.0f,shellH*(0.025f+0.01f*openAmount),-caseDistance,1.0f);
    caseView=XMMatrixLookAtLH(caseCam,XMVectorSet(0,0,0,1),XMVectorSet(0,1,0,0));
    caseProj=XMMatrixPerspectiveFovLH(XMConvertToRadians(fovDeg),caseAspect,0.08f,30.0f);
    // One canvas: draw over the whole target and shift the projection into the
    // layout rect, so models may overflow their area instead of being clipped.
    const ViewportRect fullRect{0,0,renderW,renderH};
    auto unclipped=[&](const ViewportRect& r,const XMMATRIX& proj) {
        const float tx=2.0f*(r.x+r.w*0.5f)/float(renderW)-1.0f;
        const float ty=1.0f-2.0f*(r.y+r.h*0.5f)/float(renderH);
        return proj*XMMatrixScaling(float(r.w)/float(renderW),float(r.h)/float(renderH),1.0f)*XMMatrixTranslation(tx,ty,0.0f);
    };
    // The case uses its own camera: never depth-test it against the player.
    context_->ClearDepthStencilView(depthView_.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1.0f,0);
    if(scene_.showCase && !drawViewport(fullRect,caseView,unclipped(layout.caseRect,caseProj),true,discInCase)) return false;

    discRenderRect=layout.discRect;
    if(transitionDockActive && partValid_[4]) {
        // Move the CD mesh between the case and the fixed player.
        // Both endpoints use the same model, texture and material shader.
        const XMMATRIX dockMvp=SceneModel(caseAngleDegrees,lidOpen)*caseView*caseProj;
        auto project=[&](float x,float y,float z)->XMFLOAT2 {
            const XMVECTOR p=XMVector3TransformCoord(XMVectorSet(x,y,z,1.0f),dockMvp);
            XMFLOAT3 f{}; XMStoreFloat3(&f,p);
            return {float(layout.caseRect.x)+(f.x+1.0f)*0.5f*float(layout.caseRect.w),
                float(layout.caseRect.y)+(1.0f-f.y)*0.5f*float(layout.caseRect.h)};
        };
        const float cx=partCenter_[4][0],cy=partCenter_[4][1],cz=partCenter_[4][2];
        const float rx=std::max(0.01f,(partMax_[4][0]-partMin_[4][0])*0.5f);
        const float ry=std::max(0.01f,(partMax_[4][1]-partMin_[4][1])*0.5f);
        const XMFLOAT2 c=project(cx,cy,cz),ex=project(cx+rx,cy,cz),ey=project(cx,cy+ry,cz);
        const float dockRadius=std::max(8.0f,std::max(std::hypot(ex.x-c.x,ex.y-c.y),
            std::hypot(ey.x-c.x,ey.y-c.y)));
        const float sideCx=float(playerRect.x)+float(playerRect.w)*0.5f;
        const float sideCy=float(playerRect.y)+float(playerRect.h)*0.5f;
        const float sideRadius=float(std::min(playerRect.w,playerRect.h))*0.42f;
        const float move=SmoothStep(0.0f,1.0f,1.0f-dock);
        const float outCx=c.x+(sideCx-c.x)*move;
        const float outCy=c.y+(sideCy-c.y)*move-sideRadius*0.28f*std::sin(move*XM_PI);
        const float radius=dockRadius+(sideRadius-dockRadius)*move;
        const float viewportSide=std::max(24.0f,radius*float(std::min(playerRect.w,playerRect.h))/
            std::max(8.0f,sideRadius));
        discRenderRect={int(std::lround(outCx-viewportSide*0.5f)),
            int(std::lround(outCy-viewportSide*0.5f)),
            int(std::lround(viewportSide)),int(std::lround(viewportSide))};
        if(dock<0.001f) discRenderRect=playerRect;
    }
    if(!discInCase && discVisibility>0.001f) {
        context_->ClearDepthStencilView(depthView_.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1.0f,0);
        const float discAspect=float(std::max(1,discRenderRect.w))/float(std::max(1,discRenderRect.h));
        // Fit the model's actual radius into the viewport with a small margin.
        // A fixed 1.86-unit distance cropped most of a 120 mm disc.
        const float discRadius=partValid_[4]
            ? std::max(partMax_[4][0]-partMin_[4][0],partMax_[4][1]-partMin_[4][1])*0.5f
            : 0.60f;
        const float discScale=float(std::clamp(discScalePercent_,50.0,180.0)/100.0);
        const float discTanHalf=std::tan(XMConvertToRadians(22.0f)*0.5f);
        const float discDistance=std::max(1.0f,discRadius*discScale /
            (discTanHalf*std::min(1.0f,discAspect)*0.88f)+0.20f);
        const XMVECTOR discCam=XMVectorSet(0.0f,0.0f,-discDistance,1.0f);
        const XMMATRIX discView=XMMatrixLookAtLH(discCam,XMVectorSet(0,0,0,1),XMVectorSet(0,1,0,0));
        const XMMATRIX discProj=XMMatrixPerspectiveFovLH(XMConvertToRadians(22.0f),discAspect,0.1f,std::max(10.0f,discDistance+2.0f));
        if(!drawViewport(discRenderRect,discView,discProj,false,true)) return false;
    }

    auto maskRect=[](ViewportRect rect)->RECT {
        return {rect.x,rect.y,rect.x+rect.w,rect.y+rect.h};
    };
    spectrumMasks_[0]=maskRect(layout.caseRect);
    spectrumMasks_[1]=maskRect(playerRect);
    spectrumMasks_[2]=(!discInCase && discVisibility>0.001f)?maskRect(discRenderRect):RECT{};
    if(msaaTexture_) context_->ResolveSubresource(renderTexture_.Get(),0,msaaTexture_.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
    if(freezeOutgoingScene_) {
        context_->CopyResource(frozenSceneTexture_.Get(),renderTexture_.Get());
        frozenSceneValid_=true;
    }
    }

    if(sceneOpacity<0.9999f) {
        Constants fade{}; fade.params[3]=std::clamp(sceneOpacity,0.0f,1.0f);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr=context_->Map(constantBuffer_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped);
        if(FAILED(hr)) { SetError(L"Map fade",hr); return false; }
        memcpy(mapped.pData,&fade,sizeof(fade));
        context_->Unmap(constantBuffer_.Get(),0);
        context_->OMSetRenderTargets(1,target_.GetAddressOf(),nullptr);
        context_->OMSetBlendState(fadeBlendState_.Get(),nullptr,0xFFFFFFFFu);
        D3D11_VIEWPORT viewport{0,0,float(renderW),float(renderH),0,1};
        context_->RSSetViewports(1,&viewport);
        context_->IASetInputLayout(nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(fadeVertexShader_.Get(),nullptr,0);
        context_->PSSetShader(fadePixelShader_.Get(),nullptr,0);
        context_->PSSetConstantBuffers(0,1,constantBuffer_.GetAddressOf());
        context_->Draw(3,0);
    }
    if(!CopyToHdc(dc,width,height)) return false;
    // Match the original compact player without painting over the 3D CD.
    const float playerOpacity=sceneOpacity*(transitionDockActive
        ? SmoothStep(0.15f,0.70f,1.0f-dock) : 1.0f);
    auto screenRect=[&](ViewportRect r)->RECT {
        const float invX=float(width)/float(renderW),invY=float(height)/float(renderH);
        return {int(std::lround(r.x*invX)),int(std::lround(r.y*invY)),
            int(std::lround((r.x+r.w)*invX)),int(std::lround((r.y+r.h)*invY))};
    };
    const RECT discBounds=screenRect(discRenderRect);
    const RECT playerBounds=screenRect(playerRect);
    lastCaseRect_=scene_.showCase?screenRect(layout.caseRect):RECT{};
    lastDiscRect_=!discInCase && discVisibility>0.05f ? discBounds : RECT{};
    DrawTrackFooter(dc,width,height,track);
    // Per-frame overlays use Direct2D: GDI+ holds a process-wide lock while the
    // artwork workers decode/scale scans, which stalled the render loop.
    if(BeginOverlay(dc,width,height)) {
        if(scene_.showPanel && scene_.showDisc) {
            DrawPlayerOverlay(playerBounds,discVisibility>0.001f ? &discBounds : nullptr,playerOpacity);
            DrawPlayerHub(playerBounds,discAngleDegrees,playerOpacity,
                !discInCase && discVisibility>0.001f ? &discBounds : nullptr);
        }
        DrawControls(width,height,activeAction,active,canInspectInside,artworkStatus);
        EndOverlay();
    }
    if(diagnosticLabels) DrawPartLabels(dc,width,height,caseAngleDegrees,discAngleDegrees,lidOpen,caseView,caseProj);
    lastError_.clear();
    return true;
}

} // namespace miau
