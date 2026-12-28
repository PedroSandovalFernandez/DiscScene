#pragma once
#include "Common.h"
#include "JewelCaseGeometry.h"
namespace miau {
namespace jewel {
using namespace Gdiplus;
inline PointF project(const Perspective& camera,Vec3 v) {
    const auto p=camera.Project(v); return {p.x,p.y};
}
inline void polygon(Graphics& g,const Perspective& camera,const std::vector<Vec3>& vertices,
                    Color fill,Color edge=Color(0,0,0,0)) {
    std::vector<PointF> points; points.reserve(vertices.size());
    for(auto v:vertices) points.push_back(project(camera,v));
    SolidBrush brush(fill);
    // Adjacent mesh patches must share fully covered raster edges: smoothing
    // each patch separately leaves dark hairline seams across the solid tray.
    const auto smoothing=g.GetSmoothingMode();
    g.SetSmoothingMode(SmoothingModeNone);
    g.FillPolygon(&brush,points.data(),int(points.size()));
    g.SetSmoothingMode(smoothing);
    if(edge.GetA()) { Pen pen(edge,std::max(0.5f,camera.scale*0.12f));
        pen.SetLineJoin(LineJoinRound); g.DrawPolygon(&pen,points.data(),int(points.size())); }
}
inline Vec3 radial(const JewelCaseConfig& c,float r,float a,float z) {
    return c.point(c.discCenterX+r*std::cos(a),c.discCenterY+r*std::sin(a),z);
}
inline void ring(Graphics& g,const Perspective& camera,const JewelCaseConfig& c,
                 float outer,float inner,float z,float height,Color color) {
    constexpr int segments=96;
    for(int i=0;i<segments;++i) {
        const float a=i*6.2831853f/segments,b=(i+1)*6.2831853f/segments;
        polygon(g,camera,{radial(c,outer,a,z),radial(c,outer,b,z),
            radial(c,outer,b,z+height),radial(c,outer,a,z+height)},
            color.GetA()==255?Color(255,20,23,25):Color(90,85,102,117));
        polygon(g,camera,{radial(c,outer,a,z+height),radial(c,outer,b,z+height),
            radial(c,inner,b,z+height),radial(c,inner,a,z+height)},color);
    }
}
inline void createHub(Graphics& g,const Perspective& camera,const JewelCaseConfig& c,bool clear,bool seated=false) {
    const float floor=c.wellZ();
    if(!seated) ring(g,camera,c,c.hubBaseDiameter/2,c.hubOpening/2,floor,0.4f,
         clear?Color(55,178,197,208):Color(255,42,45,49));
    // Separate, tapered flexible fingers. Gaps expose the opening underneath.
    for(int i=0;i<c.teeth;++i) {
        const float a=i*6.2831853f/c.teeth;
        const float r1=c.hubDiameter/2-c.toothLength,r2=c.hubDiameter/2;
        const float h1=std::min(0.21f,c.toothWidth/(2*r1)),h2=c.toothTip/(2*r2);
        const float z0=floor+0.4f,z1=floor+c.toothHeight;
        const auto v0=radial(c,r1,a-h1,z0),v1=radial(c,r2,a-h2,z1);
        const auto v2=radial(c,r2,a+h2,z1),v3=radial(c,r1,a+h1,z0);
        polygon(g,camera,{v0,v1,v2,v3},clear?Color(185,130,145,154):Color(255,35,38,40),
            clear?Color(115,196,210,220):Color(255,55,59,61));
        polygon(g,camera,{v1,v2,radial(c,r2-c.toothLip,a+h2,z1),
            radial(c,r2-c.toothLip,a-h2,z1)},clear?Color(185,176,191,201):Color(255,48,52,54));
    }
}
inline void createTray(Graphics& g,const Perspective& camera,const JewelCaseConfig& c,bool clear) {
    constexpr int n=120;
    std::vector<Vec3> floor;
    const auto boundary=[&](float) { return c.wellDiameter/2; };
    const float bodyLeft=-c.width/2+c.hingeWidth;
    const float bodyRight=c.width/2-c.baseSideInset;
    const auto outer=[&](float a) {
        const float cosine=std::cos(a),sine=std::sin(a);
        const float rx=cosine>=0 ? (bodyRight-c.discCenterX)/std::max(0.001f,cosine)
                                   : (c.discCenterX-bodyLeft)/std::max(0.001f,-cosine);
        const float ry=c.trayHeight/2/std::max(0.001f,std::abs(sine));
        return std::max(std::min(rx,ry),c.wellDiameter/2+0.55f);
    };
    const float top=c.trayTopZ(),bottom=c.wellZ();
    for(int i=0;i<n;++i) floor.push_back(radial(c,boundary(i*6.2831853f/n),i*6.2831853f/n,bottom));
    polygon(g,camera,floor,clear?Color(12,40,50,61):Color(255,43,47,50));
    for(int i=0;i<n;++i) {
        const float a=i*6.2831853f/n,b=(i+1)*6.2831853f/n;
        const float r0=boundary(a),r1=boundary(b);
        polygon(g,camera,{radial(c,r0,a,bottom),radial(c,r1,b,bottom),
            radial(c,r1,b,top),radial(c,r0,a,top)},
            clear?Color(32,121,145,163):Color(255,22,26,29));
        polygon(g,camera,{radial(c,r0,a,top),radial(c,r1,b,top),
            radial(c,outer(b),b,top),radial(c,outer(a),a,top)},
            clear?Color(24,184,205,218):Color(255,38,43,47));
        Pen highlight(clear?Color(105,165,183,196):Color(255,57,62,65),std::max(0.55f,camera.scale*0.18f));
        g.DrawLine(&highlight,project(camera,radial(c,r0,a,top)),project(camera,radial(c,r1,b,top)));
    }
    // The no-art fallback is opaque molded graphite, including the recessed
    // disc well. Fixed material-space grain keeps the finish matte as it turns.
    if(!clear) {
        const float grainSize=std::max(0.55f,camera.scale*0.16f);
        for(int row=0; ;++row) {
            const float y=-c.trayHeight/2+1+row*2.7f;
            if(y>=c.trayHeight/2-1) break;
            for(int col=0; ;++col) {
                const float x=bodyLeft+1+col*2.7f;
                if(x>=bodyRight-1) break;
                const unsigned hash=(unsigned(row)*73856093u)^(unsigned(col)*19349663u);
                const float jitterX=float(hash&255u)/255.0f-0.5f;
                const float jitterY=float((hash>>8)&255u)/255.0f-0.5f;
                const float px=x+jitterX,py=y+jitterY;
                const float dx=px-c.discCenterX,dy=py-c.discCenterY;
                const bool inWell=dx*dx+dy*dy<(c.wellDiameter/2-0.7f)*(c.wellDiameter/2-0.7f);
                const unsigned shade=(hash>>16)&7u;
                const int base=inWell?39:35;
                SolidBrush grain(Color(150,BYTE(base+int(shade)),BYTE(base+int(shade)+2),
                    BYTE(base+int(shade)+4)));
                const auto p=project(camera,c.point(px,py,(inWell?bottom:top)+0.045f));
                g.FillRectangle(&grain,p.X,p.Y,grainSize,grainSize);
            }
        }
    }
    // Four shallow half-round finger grips are molded into the top/bottom
    // rail. They are depressions, not holes through the tray artwork.
    for(float side:{-1.0f,1.0f}) for(float offset:{-37.0f,37.0f}) {
        const float cx=c.discCenterX+offset;
        const float cy=side*c.trayHeight/2;
        std::vector<Vec3> pocketFloor;
        std::vector<PointF> arc;
        for(int j=0;j<=24;++j) {
            const float a=j*3.14159265f/24;
            const float x=cx+c.notchWidth/2*std::cos(a);
            const float y=cy-side*c.notchDepth*std::sin(a);
            pocketFloor.push_back(c.point(x,y,top-0.65f));
            arc.push_back(project(camera,c.point(x,y,top)));
        }
        polygon(g,camera,pocketFloor,clear?Color(35,118,139,154):Color(255,29,32,36));
        Pen lip(clear?Color(105,174,194,207):Color(255,58,62,65),std::max(0.6f,camera.scale*0.18f));
        g.DrawLines(&lip,arc.data(),int(arc.size()));
    }
    ring(g,camera,c,c.supportDiameter/2,c.supportDiameter/2-c.supportWidth,
         bottom,c.supportHeight,clear?Color(85,180,199,213):Color(255,65,70,76));
    // Small molded tray retention clips, inside the outer bounds.
    for(float x:{bodyLeft+0.8f,bodyRight-0.8f})
        for(float y:{-42.0f,42.0f})
            polygon(g,camera,{c.point(x-0.5f,y-2,top),c.point(x+0.5f,y-2,top),
                c.point(x+0.5f,y+2,top),c.point(x-0.5f,y+2,top)},
                clear?Color(90,184,202,213):Color(255,48,52,55));
    createHub(g,camera,c,clear);
}
inline void createHingeSpace(Graphics& g,const Perspective& camera,const JewelCaseConfig& c,bool clear=true) {
    const float z=c.depth/2-0.45f;
    const float left=-c.width/2,right=left+c.hingeWidth;
    // The hinge bay keeps its end walls with the base when the cover swings.
    for(float side:{-1.0f,1.0f}) {
        const float y=side*c.height/2;
        polygon(g,camera,{c.point(left,y,-c.depth/2),
            c.point(right,y,-c.depth/2),c.point(right,y,z),
            c.point(left,y,z)},Color(22,161,185,201),Color(58,205,224,237));
    }
    for(float x=left+c.ribSpacing;x<right-c.ribWidth;x+=c.ribSpacing) {
        polygon(g,camera,{c.point(x,-c.height/2+1,z),c.point(x+c.ribWidth,-c.height/2+1,z),
            c.point(x+c.ribWidth,c.height/2-1,z+c.ribDepth),c.point(x,c.height/2-1,z+c.ribDepth)},
            clear?Color(24,198,213,223):Color(255,32,35,37),
            clear?Color(38,222,233,241):Color(255,49,52,54));
    }
}
inline void createFrontDetails(Graphics& g,const Perspective& camera,const JewelCaseConfig& c,float angle,float frontPaperZ) {
    auto p=[&](float x,float y,float z){return c.frontPoint(x,y,z,angle);};
    const float z=c.depth/2-c.panel/2;
    // The hinge pins sit inside the corner tabs. Their circular end faces are
    // hidden by the lid, so they must not appear as buttons on its front.
    for(float side:{-1.0f,1.0f}) {
        const float y=side*c.pivotY;
        polygon(g,camera,{p(c.pivotX()-c.pivotRadius,y-side*c.pivotRadius,z-c.pivotDepth),
            p(-c.width/2+c.hingeWidth+1,y-side*c.pivotRadius,z-c.pivotDepth),
            p(-c.width/2+c.hingeWidth+1,y+side*c.pivotRadius,z-c.pivotDepth),
            p(c.pivotX()-c.pivotRadius,y+side*c.pivotRadius,z-c.pivotDepth)},
            Color(28,174,199,216));
        // Small molded shoulders near the spine help the top/bottom hinge tabs
        // stay visible while the case rotates.
        const float tabTop=y-side*(c.pivotRadius+0.45f);
        const float tabBottom=y+side*(c.pivotRadius+0.85f);
        polygon(g,camera,{p(-c.width/2+0.55f,tabTop,frontPaperZ+0.10f),
            p(-c.width/2+c.hingeWidth*0.58f,tabTop,frontPaperZ+0.10f),
            p(-c.width/2+c.hingeWidth*0.46f,tabBottom,frontPaperZ+0.80f),
            p(-c.width/2+0.95f,tabBottom,frontPaperZ+0.72f)},
            Color(42,198,216,230),Color(110,228,238,245));
    }
    auto drawBookletRetainer=[&](float x,float side) {
        const float y=side*c.frontSize/2;
        // Outer rectangular molding remains visible from the front of the case.
        polygon(g,camera,{p(x-c.clipWidth/2,y+side*0.6f,frontPaperZ+0.05f),
            p(x+c.clipWidth/2,y+side*0.6f,frontPaperZ+0.05f),
            p(x+c.clipWidth/2,y-side*(c.clipOverlap+0.4f),frontPaperZ+0.05f),
            p(x-c.clipWidth/2,y-side*(c.clipOverlap+0.4f),frontPaperZ+0.05f)},Color(52,0,0,0));
        polygon(g,camera,{p(x-c.clipWidth/2,y+side*0.6f,frontPaperZ+0.1f),
            p(x+c.clipWidth/2,y+side*0.6f,frontPaperZ+0.1f),
            p(x+c.clipWidth/2,y-side*c.clipOverlap,frontPaperZ+c.clipDepth),
            p(x-c.clipWidth/2,y-side*c.clipOverlap,frontPaperZ+c.clipDepth)},
            Color(34,188,208,224),Color(90,220,234,244));
        // Inside, the booklet is held by a semicircular retainer instead of a flat block.
        std::vector<Vec3> shadow,clip;
        constexpr int segments=14;
        const float radius=c.clipWidth*0.58f;
        const float inset=c.clipOverlap+0.95f;
        const float baseY=y+side*0.08f;
        shadow.push_back(p(x-radius,baseY,frontPaperZ+0.02f));
        clip.push_back(p(x-radius,baseY,frontPaperZ+0.10f));
        for(int i=0;i<=segments;++i) {
            const float t=float(i)/segments;
            const float arc=3.14159265f*t;
            const float px=x-radius*std::cos(arc);
            const float py=baseY-side*inset*std::sin(arc);
            shadow.push_back(p(px,py,frontPaperZ+0.02f));
            const float lift=0.12f+c.clipDepth*(0.22f+0.78f*std::sin(arc));
            clip.push_back(p(px,py,frontPaperZ+lift));
        }
        shadow.push_back(p(x+radius,baseY,frontPaperZ+0.02f));
        clip.push_back(p(x+radius,baseY,frontPaperZ+0.10f));
        polygon(g,camera,shadow,Color(78,0,0,0));
        polygon(g,camera,clip,Color(60,206,222,234),Color(120,236,243,248));
    };
    for(float x:{c.frontCenterX-32,c.frontCenterX+32})
        for(float side:{-1.0f,1.0f})
            drawBookletRetainer(x,side);
}
inline void debugCase(Graphics& g,const Perspective& camera,const JewelCaseConfig& c,float angle) {
    Pen bounds(Color(220,60,230,135),1);
    auto line=[&](Vec3 a,Vec3 b,Pen& pen){g.DrawLine(&pen,project(camera,a),project(camera,b));};
    for(float z:{-c.depth/2,c.depth/2}) {
        const std::vector<Vec3> v={c.point(-c.width/2,-c.height/2,z),c.point(c.width/2,-c.height/2,z),
            c.point(c.width/2,c.height/2,z),c.point(-c.width/2,c.height/2,z)};
        for(int i=0;i<4;++i) line(v[i],v[(i+1)%4],bounds);
    }
    Pen pivot(Color(240,255,80,160),2);
    line(c.point(c.pivotX(),-c.height/2,c.depth/2),c.point(c.pivotX(),c.height/2,c.depth/2),pivot);
    Pen x(Color(255,250,70,70),2),y(Color(255,70,240,70),2),z(Color(255,70,120,255),2);
    line(c.point(0,0,0),c.point(20,0,0),x); line(c.point(0,0,0),c.point(0,20,0),y);
    line(c.point(0,0,0),c.point(0,0,20),z);
    FontFamily family(L"Segoe UI"); Font font(&family,12,FontStyleRegular,UnitPixel);
    SolidBrush ink(Color(255,230,240,245));
    for(const auto& pair:{std::pair{L"Front 120 x 120 / +6",c.frontPoint(c.frontCenterX,0,c.frontPaperZ(),angle)},
                         std::pair{L"Disc / Well / Hub",c.point(c.discCenterX,c.discCenterY,c.discZ())},
                         std::pair{L"Back 137 + 6.5 + 6.5",c.point(0,-c.backHeight/2,c.backPaperZ())}}) {
        const auto p=project(camera,pair.second); g.DrawString(pair.first,-1,&font,p,&ink);
    }
}
}
}
