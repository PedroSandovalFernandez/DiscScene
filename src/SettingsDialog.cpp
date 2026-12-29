#include "SettingsDialog.h"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <array>

namespace miau {
namespace {

constexpr wchar_t kClassName[] = L"DiscScene.Settings.v0224";
constexpr int kWidth=720, kHeight=616;
constexpr COLORREF kBackground=RGB(18,21,26), kPanel=RGB(27,32,40);
constexpr COLORREF kText=RGB(235,240,247), kMuted=RGB(164,178,195);
constexpr COLORREF kDisabled=RGB(112,125,142), kAccent=RGB(79,158,234);
constexpr COLORREF kBorder=RGB(54,65,78);
constexpr const wchar_t* kPages[]={L"Escena",L"Barras de nivel",L"Caja y disco",L"Arte y biblioteca"};
enum Id {
    Tabs=1100, Preset, Case, Disc, Panel, Rotate, Lyrics, Info, Progress, CaseSpeed, DiscSpeed,
    Quality, Awake, BlockFullscreen, Background, Count, Height, Gap, Sensitivity, Smoothing, Fixed, Color,
    Plastic, Reflections, Lighting, PlasticAmount, ReflectionAmount, LightAmount, Rainbow, ResetFinish,
    Online, Region, Exclude, Library, Beside, Names, FrontName, BackName, DiscName, TrayName, BookletName,
    Save, Cancel, MusicBrainz, Coveralia, Import, Heading, Hint, Restore, LanguageChoice
};
struct DialogState {
    std::shared_ptr<ConfigStore> config;
    ConfigSnapshot original{};
    std::array<std::vector<HWND>,4> pages;
    std::vector<HWND> filenames;
    COLORREF color{};
    int dpi=96;
    HFONT regular=nullptr,semibold=nullptr;
    HBRUSH background=nullptr,panel=nullptr;
    bool committed=false,closed=false,modeless=false;
    int px(int value) const { return MulDiv(value,dpi,96); }
    ~DialogState() {
        if(regular) DeleteObject(regular);
        if(semibold) DeleteObject(semibold);
        if(background) DeleteObject(background);
        if(panel) DeleteObject(panel);
    }
};

std::wstring ReadControl(HWND control) {
    if(!control) return {};
    const int len=GetWindowTextLengthW(control);
    if(len<=0) return {};
    std::wstring value(static_cast<size_t>(len)+1,L'\0');
    GetWindowTextW(control,value.data(),len+1);
    value.resize(static_cast<size_t>(len));
    return value;
}

bool ReadRegionChoice(HWND control,const wchar_t* emptyLabel,std::wstring& result) {
    result=Trim(ReadControl(control));
    if(result==emptyLabel) { result.clear(); return true; }
    if(result.empty()) return true;
    if(result.size()>2 && result[2]==L' ') result.resize(2);
    std::transform(result.begin(),result.end(),result.begin(),[](wchar_t c){return wchar_t(towupper(c));});
    return result.size()==2 && std::all_of(result.begin(),result.end(),[](wchar_t c){return c>=L'A'&&c<=L'Z';});
}

int SliderValue(HWND control) {
    return control?int(SendMessageW(control,TBM_GETPOS,0,0)):0;
}

bool IsChecked(HWND control) {
    return control && SendMessageW(control,BM_GETCHECK,0,0)==BST_CHECKED;
}

enum class Control { Tab, Button, Toggle, Slider, Combo };

void PaintControl(HWND hwnd,HDC dc,Control type) {
    auto& state=*reinterpret_cast<DialogState*>(GetWindowLongPtrW(GetParent(hwnd),GWLP_USERDATA));
    const int id=GetDlgCtrlID(hwnd);
    const auto px=[&](int value){return state.px(value);};
    RECT r{};
    GetClientRect(hwnd,&r);
    const int mid=r.bottom/2;
    const bool enabled=IsWindowEnabled(hwnd)!=FALSE;
    const bool focused=GetFocus()==hwnd;
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(hwnd,&cursor);
    const bool hovered=enabled && PtInRect(&r,cursor);
    const int saved=SaveDC(dc);
    FillRect(dc,&r,state.background);
    SetBkMode(dc,TRANSPARENT);
    SelectObject(dc,state.regular);
    SelectObject(dc,GetStockObject(DC_BRUSH));
    SelectObject(dc,GetStockObject(DC_PEN));
    const auto shape=[&](RECT rect,COLORREF fill,COLORREF line,int radius) {
        SetDCBrushColor(dc,fill);
        SetDCPenColor(dc,line);
        RoundRect(dc,rect.left,rect.top,rect.right,rect.bottom,px(radius),px(radius));
    };
    const auto label=[&](const std::wstring& text,RECT rect,COLORREF color,UINT align) {
        SetTextColor(dc,color);
        DrawTextW(dc,text.c_str(),-1,&rect,align|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    };
    if(type==Control::Tab) {
        const int selected=TabCtrl_GetCurSel(hwnd);
        for(int i=0;i<4;++i) {
            RECT tab{};
            TabCtrl_GetItemRect(hwnd,i,&tab);
            const bool active=i==selected;
            if(active || PtInRect(&tab,cursor)) {
                RECT highlight=tab;
                InflateRect(&highlight,-px(3),-px(2));
                shape(highlight,active?RGB(32,49,68):kPanel,active?RGB(44,74,104):kPanel,12);
            }
            SelectObject(dc,active?state.semibold:state.regular);
            label(Tr(kPages[i]),tab,active?RGB(152,205,255):kMuted,DT_CENTER);
            if(active) {
                RECT line{tab.left+px(22),tab.bottom-px(3),tab.right-px(22),tab.bottom};
                shape(line,kAccent,kAccent,2);
            }
        }
    } else if(type==Control::Toggle) {
        const bool checked=IsChecked(hwnd);
        const int w=px(36),h=px(20);
        const COLORREF fill=!enabled?kPanel:checked?RGB(44,123,199):hovered?RGB(60,72,86):RGB(47,56,68);
        shape({0,mid-h/2,w,mid+h/2},fill,focused?kAccent:checked?fill:kBorder,20);
        const int dot=px(14),x=checked?w-dot-px(3):px(3);
        const auto knob=enabled?kText:kDisabled;
        shape({x,mid-dot/2,x+dot,mid+(dot+1)/2},knob,knob,14);
        r.left=w+px(12);
        label(ReadControl(hwnd),r,enabled?kText:kDisabled,DT_LEFT);
    } else if(type==Control::Slider) {
        RECT thumb{},channel{};
        SendMessageW(hwnd,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
        SendMessageW(hwnd,TBM_GETCHANNELRECT,0,reinterpret_cast<LPARAM>(&channel));
        const int x=(thumb.left+thumb.right)/2;
        const int radius=px(hovered?8:7);
        const COLORREF fill=enabled?kAccent:kDisabled;
        const int half=std::max(2,px(2));
        shape({channel.left,mid-half,channel.right,mid+half},kBorder,kBorder,4);
        if(x>channel.left) shape({channel.left,mid-half,x,mid+half},fill,fill,4);
        shape({x-radius,mid-radius,x+radius,mid+radius},enabled?kText:kDisabled,fill,16);
    } else if(type==Control::Combo) {
        shape(r,kPanel,hovered || focused?kAccent:kBorder,10);
        r.left+=px(12);
        r.right-=px(32);
        label(ReadControl(hwnd),r,enabled?kText:kDisabled,DT_LEFT);
        const int x=r.right+px(16);
        SetDCPenColor(dc,enabled?kMuted:kDisabled);
        MoveToEx(dc,x-px(5),mid-px(2),nullptr);
        LineTo(dc,x,mid+px(3));
        LineTo(dc,x+px(5),mid-px(2));
    } else {
        const bool primary=id==Save;
        const bool pressed=(SendMessageW(hwnd,BM_GETSTATE,0,0)&BST_PUSHED)!=0;
        const COLORREF fill=!enabled?kPanel:primary?(pressed?RGB(31,97,158):hovered?RGB(52,139,222):RGB(37,113,189)):
            pressed?RGB(35,45,56):hovered?RGB(47,60,75):kPanel;
        shape(r,fill,focused?kAccent:primary?fill:kBorder,12);
        if(primary) SelectObject(dc,state.semibold);
        if(id==Color) {
            const auto swatch=enabled?state.color:kDisabled;
            shape({px(13),mid-px(8),px(29),mid+px(8)},swatch,swatch,6);
            r.left+=px(24);
        }
        label(ReadControl(hwnd),r,enabled?kText:kDisabled,DT_CENTER);
    }
    RestoreDC(dc,saved);
}

LRESULT CALLBACK StyledControl(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    const auto type=static_cast<Control>(data);
    if(msg==WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc=BeginPaint(hwnd,&ps);
        PaintControl(hwnd,dc,type);
        EndPaint(hwnd,&ps);
        return 0;
    }
    if(msg==WM_PRINTCLIENT || msg==WM_PRINT) {
        PaintControl(hwnd,reinterpret_cast<HDC>(wp),type);
        return 0;
    }
    if(msg==WM_ERASEBKGND) return 1;
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,StyledControl,id);
    if(msg==WM_MOUSEMOVE) {
        TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&leave);
    }
    const LRESULT result=DefSubclassProc(hwnd,msg,wp,lp);
    if(msg==WM_MOUSEMOVE || msg==WM_MOUSELEAVE || msg==WM_SETFOCUS || msg==WM_KILLFOCUS ||
       msg==WM_ENABLE || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP || msg==WM_KEYDOWN ||
       msg==BM_SETCHECK || msg==TBM_SETPOS || msg==CB_SETCURSEL || msg==TCM_SETCURSEL)
        InvalidateRect(hwnd,nullptr,FALSE);
    return result;
}

void ShowPage(HWND hwnd,DialogState& state) {
    const int page=TabCtrl_GetCurSel(GetDlgItem(hwnd,Tabs));
    for(int i=0;i<4;++i) for(HWND control:state.pages[i])
        ShowWindow(control,i==page?SW_SHOW:SW_HIDE);
    const bool online=IsChecked(GetDlgItem(hwnd,Online));
    EnableWindow(GetDlgItem(hwnd,MusicBrainz),online);
    EnableWindow(GetDlgItem(hwnd,Coveralia),online);
    for(int id:{Region,Exclude}) EnableWindow(GetDlgItem(hwnd,id),online && IsChecked(GetDlgItem(hwnd,MusicBrainz)));
    const bool library=IsChecked(GetDlgItem(hwnd,Library));
    EnableWindow(GetDlgItem(hwnd,Beside),library);
    EnableWindow(GetDlgItem(hwnd,Names),library);
    for(HWND control:state.filenames)
        ShowWindow(control,page==3 && library && IsChecked(GetDlgItem(hwnd,Names))?SW_SHOW:SW_HIDE);
    InvalidateRect(GetDlgItem(hwnd,Tabs),nullptr,FALSE);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void SetAppearance(HWND hwnd,DialogState& state,const ConfigSnapshot& cfg) {
    const auto& scene=cfg.scene;
    state.color=scene.barColor;
    for(const auto& [id,enabled]:std::initializer_list<std::pair<int,bool>>{
        {Case,scene.showCase},{Disc,scene.showDisc},{Panel,scene.showPanel},{Rotate,scene.autoRotate},
        {Lyrics,scene.showLyrics},{Info,scene.showInfo},{Progress,scene.showProgress},{Fixed,scene.fixedColor},
        {Plastic,cfg.plasticPresenceEnabled},{Reflections,cfg.caseReflectionsEnabled},
        {Lighting,cfg.caseLightEnabled},{Rainbow,cfg.discRainbowEnabled}}) CheckDlgButton(hwnd,id,enabled);
    for(const auto& [id,value]:std::initializer_list<std::pair<int,int>>{
        {CaseSpeed,int(cfg.caseDegreesPerSecond)},{DiscSpeed,int(cfg.discDegreesPerSecond)},
        {Count,scene.barCount},{Height,scene.barHeight},{Gap,scene.barGap},{Sensitivity,scene.sensitivity},
        {Smoothing,scene.smoothing},{PlasticAmount,cfg.plasticPresence},{ReflectionAmount,cfg.caseReflections},
        {LightAmount,cfg.caseLight}}) SendDlgItemMessageW(hwnd,id,TBM_SETPOS,TRUE,value);
    SendDlgItemMessageW(hwnd,Preset,CB_SETCURSEL,0,0);
    SendDlgItemMessageW(hwnd,Quality,CB_SETCURSEL,cfg.renderQualityMode,0);
    SendDlgItemMessageW(hwnd,Background,CB_SETCURSEL,cfg.backgroundVisualizerMode,0);
}

void Preview(HWND hwnd,DialogState& state) {
    auto cfg=state.config->Snapshot();
    auto checked=[&](int id){return IsChecked(GetDlgItem(hwnd,id));};
    auto selected=[&](int id){return int(SendDlgItemMessageW(hwnd,id,CB_GETCURSEL,0,0));};
    auto value=[&](int id) {
        const int n=SliderValue(GetDlgItem(hwnd,id));
        const std::wstring suffix=id==Count?L"":id==CaseSpeed || id==DiscSpeed?L"°/s":L" %";
        SetDlgItemTextW(hwnd,id+100,std::wstring(std::to_wstring(n)+suffix).c_str());
        return n;
    };
    auto& scene=cfg.scene;
    scene.showCase=checked(Case);
    scene.showDisc=checked(Disc);
    scene.showPanel=checked(Panel);
    scene.autoRotate=checked(Rotate);
    scene.showLyrics=checked(Lyrics);
    scene.showInfo=checked(Info);
    scene.showProgress=checked(Progress);
    cfg.caseDegreesPerSecond=value(CaseSpeed);
    cfg.discDegreesPerSecond=value(DiscSpeed);
    cfg.renderQualityMode=selected(Quality);
    cfg.backgroundVisualizerMode=selected(Background);
    scene.barCount=value(Count);
    scene.barHeight=value(Height);
    scene.barGap=value(Gap);
    scene.sensitivity=value(Sensitivity);
    scene.smoothing=value(Smoothing);
    scene.fixedColor=checked(Fixed);
    scene.barColor=state.color;
    cfg.plasticPresenceEnabled=checked(Plastic);
    cfg.caseReflectionsEnabled=checked(Reflections);
    cfg.caseLightEnabled=checked(Lighting);
    cfg.plasticPresence=value(PlasticAmount);
    cfg.caseReflections=value(ReflectionAmount);
    cfg.caseLight=value(LightAmount);
    cfg.discRainbowEnabled=checked(Rainbow);
    const bool hasSpectrum=cfg.backgroundVisualizerMode!=3;
    EnableWindow(GetDlgItem(hwnd,Fixed),hasSpectrum);
    EnableWindow(GetDlgItem(hwnd,Color),hasSpectrum && scene.fixedColor);
    const wchar_t* hint=!hasSpectrum?Tr(L"Selecciona un estilo para mostrar el fondo musical."):
        scene.fixedColor?Tr(L"El color elegido se usa en todos los álbumes."):Tr(L"Las barras toman los colores de la portada.");
    if(ReadControl(GetDlgItem(hwnd,Hint))!=hint) SetDlgItemTextW(hwnd,Hint,hint);
    InvalidateRect(GetDlgItem(hwnd,Color),nullptr,FALSE);
    EnableWindow(GetDlgItem(hwnd,Panel),scene.showDisc);
    EnableWindow(GetDlgItem(hwnd,CaseSpeed),scene.autoRotate && scene.showCase);
    EnableWindow(GetDlgItem(hwnd,DiscSpeed),scene.autoRotate && scene.showDisc);
    EnableWindow(GetDlgItem(hwnd,PlasticAmount),cfg.plasticPresenceEnabled);
    EnableWindow(GetDlgItem(hwnd,ReflectionAmount),cfg.caseReflectionsEnabled);
    EnableWindow(GetDlgItem(hwnd,LightAmount),cfg.caseLightEnabled);
    for(int id:{CaseSpeed,DiscSpeed,Count,Height,Gap,Sensitivity,Smoothing,PlasticAmount,ReflectionAmount,LightAmount}) {
        if(id>=Count && id<=Smoothing) EnableWindow(GetDlgItem(hwnd,id),cfg.backgroundVisualizerMode<2);
        EnableWindow(GetDlgItem(hwnd,id+100),IsWindowEnabled(GetDlgItem(hwnd,id)));
    }
    state.config->UpdateAppearancePreview(cfg);
}

LRESULT CALLBACK WndProc(HWND hwnd,UINT msg,WPARAM wParam,LPARAM lParam) {
    auto* state=reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    switch(msg) {
    case WM_NCCREATE: {
        const auto* cs=reinterpret_cast<CREATESTRUCTW*>(lParam);
        state=static_cast<DialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(state));
        return TRUE;
    }
    case WM_CREATE: {
        const auto cfg=state->config->Snapshot();
        state->original=cfg;
        const auto px=[&](int value){return state->px(value);};
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        state->dpi=std::min<int>(GetDpiForWindow(hwnd),MulDiv(work.bottom-work.top,96,kHeight+50));
        const auto makeFont=[&](int size,int weight) {
            return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        };
        state->regular=makeFont(15,FW_NORMAL);
        state->semibold=makeFont(15,FW_SEMIBOLD);
        state->background=CreateSolidBrush(kBackground);
        state->panel=CreateSolidBrush(kPanel);
        const BOOL dark=TRUE;
        DwmSetWindowAttribute(hwnd,20,&dark,sizeof(dark));
        RECT bounds{0,0,px(kWidth),px(kHeight)};
        AdjustWindowRectExForDpi(&bounds,GetWindowLongW(hwnd,GWL_STYLE),FALSE,
            GetWindowLongW(hwnd,GWL_EXSTYLE),GetDpiForWindow(hwnd));
        const int width=bounds.right-bounds.left,height=bounds.bottom-bounds.top;
        SetWindowPos(hwnd,nullptr,work.left+std::max(0L,(work.right-work.left-width)/2),
            work.top+std::max(0L,(work.bottom-work.top-height)/2),width,height,SWP_NOZORDER|SWP_NOACTIVATE);
        int page=-1;
        auto add=[&](const wchar_t* type,const wchar_t* label,int id,int x,int y,int w,int h,DWORD style) {
            HWND control=CreateWindowW(type,label,WS_CHILD|style,px(x),px(y),px(w),px(h),hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),g_hInstance,nullptr);
            SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(id==Heading?state->semibold:state->regular),TRUE);
            if(page>=0) state->pages[page].push_back(control);
            else ShowWindow(control,SW_SHOW);
            return control;
        };
        auto text=[&](const wchar_t* label,int x,int y,int w=650,int id=0) {
            return add(L"STATIC",label,id,x,y,w,24,SS_LEFT|SS_CENTERIMAGE);
        };
        auto styled=[](HWND control,Control type) {
            SetWindowSubclass(control,StyledControl,1,static_cast<DWORD_PTR>(type));
            return control;
        };
        auto button=[&](const wchar_t* label,int id,int x,int y,int w) {
            return styled(add(L"BUTTON",label,id,x,y,w,38,WS_TABSTOP|BS_PUSHBUTTON),Control::Button);
        };
        auto check=[&](const wchar_t* label,int id,int x,int y,bool enabled,int w=318) {
            auto c=styled(add(L"BUTTON",label,id,x,y,w,30,WS_TABSTOP|BS_AUTOCHECKBOX),Control::Toggle);
            SendMessageW(c,BM_SETCHECK,enabled?BST_CHECKED:BST_UNCHECKED,0);
        };
        auto list=[&](int id,int x,int y,int w,std::initializer_list<const wchar_t*> values,int selection) {
            auto c=styled(add(L"COMBOBOX",L"",id,x,y,w,300,
                WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS),Control::Combo);
            SendMessageW(c,CB_SETITEMHEIGHT,-1,px(28));
            SendMessageW(c,CB_SETITEMHEIGHT,0,px(32));
            for(const auto* v:values) SendMessageW(c,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(v));
            SendMessageW(c,CB_SETCURSEL,selection,0);
            return c;
        };
        auto slider=[&](const wchar_t* label,int id,int y,int min,int max,int value) {
            text(label,32,y+3,180);
            auto c=styled(add(TRACKBAR_CLASSW,L"",id,220,y,380,32,WS_TABSTOP|TBS_NOTICKS),Control::Slider);
            SendMessageW(c,TBM_SETRANGE,TRUE,MAKELPARAM(min,max));
            SendMessageW(c,TBM_SETPOS,TRUE,value);
            add(L"STATIC",L"",id+100,610,y+3,78,24,SS_RIGHT|SS_CENTERIMAGE);
        };
        const auto tabs=styled(add(WC_TABCONTROLW,L"",Tabs,20,12,680,46,WS_TABSTOP|TCS_FIXEDWIDTH),Control::Tab);
        TabCtrl_SetItemSize(tabs,px(168),px(40));
        for(const wchar_t* name:kPages) {
            TCITEMW item{};
            item.mask=TCIF_TEXT;
            item.pszText=const_cast<wchar_t*>(Tr(name));
            TabCtrl_InsertItem(tabs,TabCtrl_GetItemCount(tabs),&item);
        }
        const auto& scene=cfg.scene;
        page=0;
        text(Tr(L"Preajuste"),32,77,170,Heading);
        list(Preset,220,71,468,{Tr(L"Personalizado"),Tr(L"Caja y CD"),Tr(L"Solo disco"),Tr(L"Minimalista")},0);
        text(Tr(L"Elementos de la escena"),32,122,325,Heading);
        text(Tr(L"Información de reproducción"),372,122,316,Heading);
        check(Tr(L"Mostrar caja"),Case,32,157,scene.showCase);
        check(Tr(L"Mostrar CD"),Disc,32,191,scene.showDisc);
        check(Tr(L"Mostrar panel 2D del CD"),Panel,32,225,scene.showPanel);
        check(Tr(L"Mostrar letra"),Lyrics,372,157,scene.showLyrics);
        check(Tr(L"Mostrar canción, artista y álbum"),Info,372,191,scene.showInfo);
        check(Tr(L"Mostrar progreso"),Progress,372,225,scene.showProgress);
        check(Tr(L"Giro automático"),Rotate,32,269,scene.autoRotate);
        slider(Tr(L"Velocidad de la caja"),CaseSpeed,303,0,90,int(cfg.caseDegreesPerSecond));
        slider(Tr(L"Velocidad del CD"),DiscSpeed,342,0,180,int(cfg.discDegreesPerSecond));
        text(Tr(L"Calidad gráfica"),32,395,180);
        list(Quality,220,389,468,{Tr(L"Ligera (70 %)"),Tr(L"Equilibrada (85 %)"),Tr(L"Alta (100 %)")},cfg.renderQualityMode);
        check(Tr(L"Mantener la pantalla activa"),Awake,32,443,cfg.keepAwakeWhileActive);
        check(Tr(L"Bloquear doble clic a pantalla completa"),BlockFullscreen,340,443,cfg.blockVisualizationFullscreen,355);
        page=1;
        text(Tr(L"Estilo"),32,77,170,Heading);
        list(Background,220,71,468,{Tr(L"Barras"),Tr(L"Barras en espejo"),Tr(L"Onda"),Tr(L"Apagado")},cfg.backgroundVisualizerMode);
        text(Tr(L"Forma y movimiento"),32,125,410,Heading);
        slider(Tr(L"Cantidad de barras"),Count,161,8,64,scene.barCount);
        slider(Tr(L"Altura"),Height,202,10,130,scene.barHeight);
        slider(Tr(L"Separación"),Gap,243,0,90,scene.barGap);
        slider(Tr(L"Sensibilidad"),Sensitivity,284,10,200,scene.sensitivity);
        slider(Tr(L"Suavizado"),Smoothing,325,0,100,scene.smoothing);
        text(Tr(L"Color"),32,375,160,Heading);
        check(Tr(L"Usar un color fijo"),Fixed,32,412,scene.fixedColor);
        button(Tr(L"Elegir color…"),Color,465,408,223);
        text(Tr(L"Las barras toman los colores de la portada."),32,453,650,Hint);
        page=2;
        text(Tr(L"Acabado de la caja"),32,74,400,Heading);
        check(Tr(L"Plástico visible"),Plastic,32,108,cfg.plasticPresenceEnabled);
        slider(Tr(L"Intensidad"),PlasticAmount,144,0,100,cfg.plasticPresence);
        check(Tr(L"Reflejos"),Reflections,32,190,cfg.caseReflectionsEnabled);
        slider(Tr(L"Intensidad"),ReflectionAmount,226,0,100,cfg.caseReflections);
        check(Tr(L"Iluminación"),Lighting,32,272,cfg.caseLightEnabled);
        slider(Tr(L"Intensidad"),LightAmount,308,0,100,cfg.caseLight);
        text(Tr(L"Disco"),32,367,160,Heading);
        check(Tr(L"Arcoíris del CD"),Rainbow,32,408,cfg.discRainbowEnabled);
        button(Tr(L"Restaurar acabado"),ResetFinish,465,404,223);
        page=3;
        check(Tr(L"Descargar las imágenes que falten"),Online,32,72,cfg.onlineEnabled,650);
        check(L"MusicBrainz",MusicBrainz,32,108,cfg.useMusicBrainz,215);
        check(L"Coveralia",Coveralia,270,108,cfg.useCoveralia,200);
        const auto regionList=[&](int id,int x,const std::wstring& current,const wchar_t* empty) {
            auto c=list(id,x,150,168,{empty,Tr(L"MX - México"),Tr(L"US - Estados Unidos"),Tr(L"CA - Canadá"),Tr(L"GB - Reino Unido"),
                Tr(L"JP - Japón"),Tr(L"DE - Alemania"),Tr(L"FR - Francia"),Tr(L"ES - España"),Tr(L"BR - Brasil"),Tr(L"AR - Argentina"),
                Tr(L"XE - Europa"),Tr(L"XW - Mundial")},0);
            if(!current.empty()) {
                int found=int(SendMessageW(c,CB_FINDSTRING,-1,reinterpret_cast<LPARAM>(current.c_str())));
                if(found<0) found=int(SendMessageW(c,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(current.c_str())));
                SendMessageW(c,CB_SETCURSEL,found,0);
            }
        };
        text(Tr(L"Región de MB"),32,155,124);
        regionList(Region,158,cfg.artworkRegion,Tr(L"Todas"));
        text(Tr(L"Excluir en MB"),384,155,126);
        regionList(Exclude,520,cfg.excludedArtworkRegion,Tr(L"Ninguna"));
        check(Tr(L"Usar imágenes de mi biblioteca"),Library,32,205,cfg.useLibrary,650);
        text(Tr(L"Coloca las imágenes junto a la canción. AIMP permite localizar esa carpeta."),32,239,656,Hint);
        text(Tr(L"cover, back, cd, tray y booklet · JPG, PNG, JPEG o BMP"),32,263,656,Hint);
        check(Tr(L"Guardar copias junto a la música sin reemplazar archivos existentes"),Beside,32,290,cfg.saveBesideMusic,656);
        check(Tr(L"Personalizar nombres"),Names,32,324,false,650);
        int y=358;
        const auto filename=[&](int id,const wchar_t* label,const std::wstring& name) {
            state->filenames.push_back(text(label,32,y,160));
            state->filenames.push_back(add(L"EDIT",name.c_str(),id,220,y,468,24,WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL));
            y+=26;
        };
        filename(FrontName,Tr(L"Portada"),cfg.frontName);
        filename(BackName,Tr(L"Contraportada"),cfg.backName);
        filename(DiscName,L"CD",cfg.discName);
        filename(TrayName,Tr(L"Bandeja"),cfg.trayName);
        filename(BookletName,Tr(L"Libreto"),cfg.bookletName);
        page=-1;
        text(Tr(L"Idioma"),32,510,170,Heading);
        list(LanguageChoice,220,504,468,{L"Español",L"English",L"Português (Brasil)",L"Français"},int(cfg.language));
        button(Tr(L"Importar ajustes…"),Import,24,562,172);
        button(Tr(L"Restaurar ajustes"),Restore,206,562,174);
        button(Tr(L"Cancelar"),Cancel,398,562,102);
        button(Tr(L"Guardar cambios"),Save,510,562,186);
        SetAppearance(hwnd,*state,cfg);
        ShowPage(hwnd,*state);
        Preview(hwnd,*state);
        return 0;
    }
    case WM_NOTIFY:
        if(state && reinterpret_cast<NMHDR*>(lParam)->code==TCN_SELCHANGE) ShowPage(hwnd,*state);
        return 0;
    case WM_ERASEBKGND: {
        if(!state || !state->background) break;
        const auto dc=reinterpret_cast<HDC>(wParam);
        RECT rect{};
        GetClientRect(hwnd,&rect);
        FillRect(dc,&rect,state->background);
        const int y=state->px(549);
        RECT line{0,y,rect.right,y+1};
        SetDCBrushColor(dc,kBorder);
        FillRect(dc,&line,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        if(!state) break;
        const auto dc=reinterpret_cast<HDC>(wParam);
        const auto control=reinterpret_cast<HWND>(lParam);
        const int id=GetDlgCtrlID(control);
        const bool plain=msg==WM_CTLCOLORSTATIC;
        SetTextColor(dc,!IsWindowEnabled(control)?kDisabled:id==Hint?kMuted:
            id>=CaseSpeed+100 && id<=LightAmount+100?RGB(146,201,255):kText);
        SetBkColor(dc,plain?kBackground:kPanel);
        return reinterpret_cast<LRESULT>(plain?state->background:state->panel);
    }
    case WM_DRAWITEM: {
        auto* item=reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if(!state || item->CtlType!=ODT_COMBOBOX || item->itemID==UINT(-1)) break;
        const bool selected=(item->itemState&ODS_SELECTED)!=0;
        const auto dc=item->hDC;
        SetDCBrushColor(dc,selected?RGB(39,80,119):kPanel);
        FillRect(dc,&item->rcItem,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetTextColor(dc,kText);
        SetBkMode(dc,TRANSPARENT);
        const auto length=SendMessageW(item->hwndItem,CB_GETLBTEXTLEN,item->itemID,0);
        if(length<0) return TRUE;
        std::wstring value(size_t(length)+1,L'\0');
        SendMessageW(item->hwndItem,CB_GETLBTEXT,item->itemID,reinterpret_cast<LPARAM>(value.data()));
        RECT r=item->rcItem;
        r.left+=state->px(12);
        DrawTextW(dc,value.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
        return TRUE;
    }
    case WM_HSCROLL:
        if(state) Preview(hwnd,*state);
        return 0;
    case WM_COMMAND: {
        if(!state) break;
        const int id=LOWORD(wParam);
        if(id==Cancel) { DestroyWindow(hwnd); return 0; }
        if(id==Restore) {
            SetAppearance(hwnd,*state,ConfigSnapshot{});
            Preview(hwnd,*state);
            return 0;
        }
        if(id==Import) {
            wchar_t path[32768]{};
            OPENFILENAMEW picker{};
            picker.lStructSize=sizeof(picker);
            picker.hwndOwner=hwnd;
            std::wstring filter=Tr(L"Configuración del visualizador");
            constexpr wchar_t extensions[]=L"\0*.ini\0";
            filter.append(extensions,std::size(extensions)-1);
            picker.lpstrFilter=filter.c_str();
            picker.lpstrFile=path;
            picker.nMaxFile=std::size(path);
            picker.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(!GetOpenFileNameW(&picker)) return 0;
            ConfigStore previous(path);
            previous.Load();
            auto imported=previous.Snapshot();
            imported.language=state->original.language;
            imported.musicBrainzContact.clear();
            imported.saveBesideMusic=false;
            if(!state->config->SaveSettings(imported)) {
                MessageBoxW(hwnd,Tr(L"No se pudieron importar los ajustes."),Tr(L"Visualizador"),MB_OK|MB_ICONERROR);
                return 0;
            }
            state->committed=true;
            DestroyWindow(hwnd);
            return 0;
        }
        if(id==Save) {
            auto cfg=state->config->Snapshot();
            const auto choice=SendDlgItemMessageW(hwnd,LanguageChoice,CB_GETCURSEL,0,0);
            if(choice>=0 && size_t(choice)<languageCodes.size()) cfg.language=static_cast<Language>(choice);
            cfg.onlineEnabled=IsChecked(GetDlgItem(hwnd,Online));
            cfg.useMusicBrainz=IsChecked(GetDlgItem(hwnd,MusicBrainz));
            cfg.useCoveralia=IsChecked(GetDlgItem(hwnd,Coveralia));
            if(cfg.onlineEnabled && !cfg.useMusicBrainz && !cfg.useCoveralia) {
                TabCtrl_SetCurSel(GetDlgItem(hwnd,Tabs),3);
                ShowPage(hwnd,*state);
                MessageBoxW(hwnd,Tr(L"Elige una fuente de arte o desactiva las descargas."),Tr(L"Arte y biblioteca"),MB_OK|MB_ICONWARNING);
                return 0;
            }
            cfg.useLibrary=IsChecked(GetDlgItem(hwnd,Library));
            cfg.saveBesideMusic=cfg.useLibrary && IsChecked(GetDlgItem(hwnd,Beside));
            cfg.keepAwakeWhileActive=IsChecked(GetDlgItem(hwnd,Awake));
            cfg.blockVisualizationFullscreen=IsChecked(GetDlgItem(hwnd,BlockFullscreen));
            cfg.frontName=Trim(ReadControl(GetDlgItem(hwnd,FrontName)));
            cfg.backName=Trim(ReadControl(GetDlgItem(hwnd,BackName)));
            cfg.discName=Trim(ReadControl(GetDlgItem(hwnd,DiscName)));
            cfg.trayName=Trim(ReadControl(GetDlgItem(hwnd,TrayName)));
            cfg.bookletName=Trim(ReadControl(GetDlgItem(hwnd,BookletName)));
            for(const auto* name:{&cfg.frontName,&cfg.backName,&cfg.discName,&cfg.trayName,&cfg.bookletName}) {
                if(name->empty() || name->find_first_of(L"\\/:*?\"<>|")!=std::wstring::npos || *name==L"." || *name==L"..") {
                    MessageBoxW(hwnd,Tr(L"Escribe un nombre de archivo para cada pieza, sin rutas."),Tr(L"Arte y biblioteca"),MB_OK|MB_ICONWARNING);
                    return 0;
                }
            }
            if(!ReadRegionChoice(GetDlgItem(hwnd,Region),Tr(L"Todas"),cfg.artworkRegion) ||
               !ReadRegionChoice(GetDlgItem(hwnd,Exclude),Tr(L"Ninguna"),cfg.excludedArtworkRegion) ||
               (!cfg.artworkRegion.empty() && cfg.artworkRegion==cfg.excludedArtworkRegion)) {
                MessageBoxW(hwnd,Tr(L"Revisa las regiones de MusicBrainz."),Tr(L"Arte y biblioteca"),MB_OK|MB_ICONWARNING);
                return 0;
            }
            if(!state->config->SaveSettings(cfg)) {
                MessageBoxW(hwnd,Tr(L"No se pudo guardar la configuración."),Tr(L"Visualizador"),MB_OK|MB_ICONERROR);
                return 0;
            }
            SetLanguage(cfg.language);
            state->committed=true;
            DestroyWindow(hwnd);
            return 0;
        }
        if(id==Library || id==Names || id==Online || id==MusicBrainz) { ShowPage(hwnd,*state); return 0; }
        if(id==Color) {
            static COLORREF custom[16]{};
            CHOOSECOLORW picker{};
            picker.lStructSize=sizeof(picker);
            picker.hwndOwner=hwnd;
            picker.rgbResult=state->color;
            picker.lpCustColors=custom;
            picker.Flags=CC_RGBINIT|CC_FULLOPEN;
            if(ChooseColorW(&picker)) state->color=picker.rgbResult;
        }
        if(id==Preset && HIWORD(wParam)==CBN_SELCHANGE) {
            const int choice=int(SendDlgItemMessageW(hwnd,Preset,CB_GETCURSEL,0,0));
            if(choice>0) {
                CheckDlgButton(hwnd,Case,choice!=2);
                CheckDlgButton(hwnd,Disc,choice!=3);
                CheckDlgButton(hwnd,Panel,choice==1);
                CheckDlgButton(hwnd,Info,TRUE);
                CheckDlgButton(hwnd,Lyrics,choice!=3);
                CheckDlgButton(hwnd,Progress,choice!=3);
                CheckDlgButton(hwnd,Rotate,choice!=3);
                SendDlgItemMessageW(hwnd,Background,CB_SETCURSEL,choice==3?3:1,0);
            }
        } else if(id>=Case && id<=Progress) SendDlgItemMessageW(hwnd,Preset,CB_SETCURSEL,0,0);
        if(id==ResetFinish) {
            for(int control:{Plastic,Reflections,Lighting,Rainbow}) CheckDlgButton(hwnd,control,TRUE);
            SendDlgItemMessageW(hwnd,PlasticAmount,TBM_SETPOS,TRUE,65);
            SendDlgItemMessageW(hwnd,ReflectionAmount,TBM_SETPOS,TRUE,75);
            SendDlgItemMessageW(hwnd,LightAmount,TBM_SETPOS,TRUE,75);
        }
        if(HIWORD(wParam)==BN_CLICKED || HIWORD(wParam)==CBN_SELCHANGE) Preview(hwnd,*state);
        return 0;
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        if(state && state->modeless) delete state;
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if(state) {
            if(!state->committed) state->config->UpdateAppearancePreview(state->original);
            state->closed=true;
        }
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wParam,lParam);
}

void EnsureClass() {
    static std::once_flag once;
    std::call_once(once,[]{
        INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX),ICC_BAR_CLASSES|ICC_TAB_CLASSES};
        InitCommonControlsEx(&controls);
        WNDCLASSW wc{};
        wc.lpfnWndProc=WndProc;
        wc.hInstance=g_hInstance;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hbrBackground=nullptr;
        wc.lpszClassName=kClassName;
        RegisterClassW(&wc);
    });
}

} // namespace

HWND SettingsDialog::ShowModeless(const std::shared_ptr<ConfigStore>& config) {
    if(!config) return nullptr;
    EnsureClass();
    auto state=std::make_unique<DialogState>();
    state->config=config;
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const int x=work.left+std::max(0L,(work.right-work.left-kWidth)/2);
    const int y=work.top+std::max(0L,(work.bottom-work.top-kHeight)/2);
    HWND hwnd=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_DLGMODALFRAME,kClassName,
        Tr(L"Ajustes de DiscScene"),WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,
        x,y,kWidth,kHeight,nullptr,nullptr,g_hInstance,state.get());
    if(!hwnd) return nullptr;
    state->modeless=true;
    state.release(); // Window owns the state until WM_NCDESTROY.
    ShowWindow(hwnd,SW_SHOW); SetForegroundWindow(hwnd);
    return hwnd;
}

void SettingsDialog::Show(HWND parent,const std::shared_ptr<ConfigStore>& config) {
    if(!config) return;
    EnsureClass();
    DialogState state{};
    state.config=config;
    constexpr int width=kWidth;
    constexpr int height=kHeight;
    RECT parentRect{};
    if(!parent || !GetWindowRect(parent,&parentRect)) parentRect={0,0,GetSystemMetrics(SM_CXSCREEN),GetSystemMetrics(SM_CYSCREEN)};
    const int x=parentRect.left+((parentRect.right-parentRect.left)-width)/2;
    const int y=parentRect.top+((parentRect.bottom-parentRect.top)-height)/2;
    HWND hwnd=CreateWindowExW(WS_EX_DLGMODALFRAME,kClassName,Tr(L"Ajustes de DiscScene"),
        WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,x,y,width,height,parent,nullptr,g_hInstance,&state);
    if(!hwnd) return;
    if(parent) EnableWindow(parent,FALSE);
    ShowWindow(hwnd,SW_SHOW); UpdateWindow(hwnd);
    MSG msg{}; bool repostQuit=false; int quitCode=0;
    while(!state.closed && GetMessageW(&msg,nullptr,0,0)>0) {
        if(!IsDialogMessageW(hwnd,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if(msg.message==WM_QUIT) { repostQuit=true; quitCode=static_cast<int>(msg.wParam); }
    if(parent) { EnableWindow(parent,TRUE); SetActiveWindow(parent); }
    if(repostQuit) PostQuitMessage(quitCode);
}

} // namespace miau
