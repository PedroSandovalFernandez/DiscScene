#include "ArtworkDialog.h"
#include "BarcodeDetector.h"
#include "BackColorCorrection.h"
#include "TrayFallbackColor.h"
#include "../resources/resource.h"
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

namespace miau {
namespace {
constexpr wchar_t kArtworkWindowClass[]=L"DiscScene.ArtworkWindow.v19";
constexpr UINT_PTR kRefreshTimer=1;
constexpr int kSearchButton=1010;
LRESULT CALLBACK SearchInput(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if(msg==WM_KEYDOWN && wp==VK_RETURN) {
        SendMessageW(GetParent(hwnd),WM_COMMAND,kSearchButton,0);
        return 0;
    }
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,SearchInput,id);
    return DefSubclassProc(hwnd,msg,wp,lp);
}

constexpr UINT kRefreshIntervalMs=150;
constexpr ULONGLONG kVisualBatchMs=550;

INT_PTR CALLBACK SearchDialogProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam) {
    constexpr int maxLength=512;
    if(message==WM_INITDIALOG) {
        SetWindowTextW(hwnd,Tr(L"Buscar arte"));
        SetDlgItemTextW(hwnd,IDC_SEARCH_ALBUM_LABEL,Tr(L"&Álbum"));
        SetDlgItemTextW(hwnd,IDC_SEARCH_ARTIST_LABEL,Tr(L"&Artista"));
        SetDlgItemTextW(hwnd,IDOK,Tr(L"&Buscar"));
        SetDlgItemTextW(hwnd,IDCANCEL,Tr(L"Cancelar"));
        auto* terms=reinterpret_cast<ArtworkSearchTerms*>(lParam);
        SetWindowLongPtrW(hwnd,DWLP_USER,lParam);
        SendDlgItemMessageW(hwnd,IDC_SEARCH_ALBUM,EM_SETLIMITTEXT,maxLength,0);
        SendDlgItemMessageW(hwnd,IDC_SEARCH_ARTIST,EM_SETLIMITTEXT,maxLength,0);
        SetDlgItemTextW(hwnd,IDC_SEARCH_ALBUM,terms->album.c_str());
        SetDlgItemTextW(hwnd,IDC_SEARCH_ARTIST,terms->artist.c_str());
        return TRUE;
    }
    if(message!=WM_COMMAND) return FALSE;
    switch(LOWORD(wParam)) {
    case IDOK: {
        wchar_t album[maxLength+1]{},artist[maxLength+1]{};
        GetDlgItemTextW(hwnd,IDC_SEARCH_ALBUM,album,maxLength+1);
        GetDlgItemTextW(hwnd,IDC_SEARCH_ARTIST,artist,maxLength+1);
        ArtworkSearchTerms edited{Trim(album),Trim(artist)};
        if(edited.album.empty() || edited.artist.empty()) {
            MessageBoxW(hwnd,Tr(L"Escribe el álbum y el artista."),Tr(L"Buscar arte"),MB_OK|MB_ICONINFORMATION);
            SetFocus(GetDlgItem(hwnd,edited.album.empty()?IDC_SEARCH_ALBUM:IDC_SEARCH_ARTIST));
            return TRUE;
        }
        *reinterpret_cast<ArtworkSearchTerms*>(GetWindowLongPtrW(hwnd,DWLP_USER))=std::move(edited);
        EndDialog(hwnd,IDOK);
        return TRUE;
    }
    case IDCANCEL:
        EndDialog(hwnd,IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

const std::optional<std::filesystem::path>& ArtworkForPart(const ArtworkPaths& art,ArtworkPart part) {
    switch(part) {
    case ArtworkPart::Front:return art.front;
    case ArtworkPart::Back:return art.back;
    case ArtworkPart::Disc:return art.disc;
    case ArtworkPart::Tray:return art.tray;
    case ArtworkPart::Booklet:return art.booklet;
    }
    return art.front;
}

bool RecycleAlbumArtwork(const std::filesystem::path& file,const std::filesystem::path& folder,bool embeddedFront) {
    std::error_code ec;
    if(!std::filesystem::equivalent(file.parent_path(),folder,ec) || ec) return embeddedFront;
    if(!std::filesystem::is_regular_file(file,ec) || ec) return false;
    std::wstring from=file.wstring(); from.push_back(L'\0'); from.push_back(L'\0');
    SHFILEOPSTRUCTW op{}; op.wFunc=FO_DELETE; op.pFrom=from.c_str();
    op.fFlags=FOF_ALLOWUNDO|FOF_NOCONFIRMATION|FOF_NOERRORUI|FOF_SILENT;
    return SHFileOperationW(&op)==0 && !op.fAnyOperationsAborted;
}

bool OpenUrl(const std::wstring& url) {
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
}

bool ChooseTrayColor(HWND owner,const std::filesystem::path& folder,COLORREF& selected) {
    static COLORREF custom[16]{
        RGB(24,24,24),RGB(64,64,64),RGB(96,96,96),RGB(160,160,160),
        RGB(255,255,255),RGB(80,110,130),RGB(110,150,145),RGB(120,95,75)};
    const auto current=ResolveTrayFallbackColor(folder);
    CHOOSECOLORW choose{};
    choose.lStructSize=sizeof(choose);
    choose.hwndOwner=owner;
    choose.rgbResult=RGB(current.rgb[0],current.rgb[1],current.rgb[2]);
    choose.lpCustColors=custom;
    choose.Flags=CC_FULLOPEN|CC_RGBINIT;
    if(!ChooseColorW(&choose)) return false;
    selected=choose.rgbResult;
    return true;
}

void EnsureArtworkClass() {
    static std::once_flag once;
    std::call_once(once,[]{
        WNDCLASSW wc{};
        wc.lpfnWndProc=ArtworkDialog::WndProc;
        wc.hInstance=g_hInstance;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hbrBackground=CreateSolidBrush(RGB(18,21,26));
        wc.lpszClassName=kArtworkWindowClass;
        wc.style=0;
        RegisterClassW(&wc);
    });
}
}

ArtworkDialog::ArtworkDialog(OnlineArtworkDownloader& downloader,
                             std::shared_ptr<ConfigStore> config,
                             Logger& logger,
                             std::function<void(const std::wstring&, ArtworkPart)> onArtworkChanged)
    :downloader_(downloader),config_(std::move(config)),logger_(logger),onArtworkChanged_(std::move(onArtworkChanged)) {}

ArtworkDialog::~ArtworkDialog(){ Close(); DestroyBackBuffer(); }

std::optional<ArtworkSearchTerms> ArtworkDialog::PromptSearch(HWND owner,const TrackMetadata& metadata,
                                                            const std::filesystem::path& folder) {
    ArtworkSearchTerms initial{Trim(metadata.album),Trim(metadata.artist)};
    if(initial.album.empty()) initial.album=Trim(folder.filename().wstring());
    if(initial.artist.empty()) initial.artist=Trim(folder.parent_path().filename().wstring());
    auto terms=initial;
    if(DialogBoxParamW(g_hInstance,MAKEINTRESOURCEW(IDD_ARTWORK_SEARCH),owner,SearchDialogProc,
        reinterpret_cast<LPARAM>(&terms))!=IDOK) return std::nullopt;
    if(terms.album==initial.album && terms.artist==initial.artist) return ArtworkSearchTerms{};
    return terms;
}

void ArtworkDialog::Show(const TrackMetadata& metadata,const std::filesystem::path& folder) {
    if(folder.empty()) return;
    const bool albumChanged=!folder_.empty() && folder_!=folder;
    if(hwnd_ && albumChanged) downloader_.CancelArtworkSearch(folder_);
    if(albumChanged) barcodeCache_.clear();
    metadata_=metadata; folder_=folder; configSnapshot_=config_->Snapshot();
    lastVisualCommit_=0;
    hadLiveStatus_=false;
    cropMode_=false; cropDragging_=false; cropImage_.reset(); discCrop_={};
    recycle_={};
    view_={}; view_.bookletGallery=true; view_.artworkPart=ArtworkPart::Front;
    const auto local=downloader_.ResolveLocal(folder_,configSnapshot_);
    for(const auto part:{ArtworkPart::Front,ArtworkPart::Back,ArtworkPart::Disc,ArtworkPart::Tray,ArtworkPart::Booklet}) {
        if(!ArtworkForPart(local,part)) { view_.artworkPart=part; break; }
    }
    view_.bookletPage=0; view_.galleryRequestedPage=-1;
    if(hwnd_) {
        SetWindowTextW(albumEdit_,metadata.album.c_str());
        SetWindowTextW(artistEdit_,metadata.artist.c_str());
        LayoutSearch();
        ShowWindow(hwnd_,SW_RESTORE); SetForegroundWindow(hwnd_); RefreshView();
        const auto choices=downloader_.Options(view_.artworkPart,folder_,configSnapshot_.artworkRegion,configSnapshot_.excludedArtworkRegion);
        if(choices.empty()) {
            const auto ticket=downloader_.RequestArtwork(view_.artworkPart,metadata_,folder_,configSnapshot_);
            view_.artworkStatus=ticket?std::wstring(Tr(L"Buscando opciones para "))+Tr(ArtworkPartNames[static_cast<size_t>(view_.artworkPart)])+L"...":
                Tr(L"Activa las descargas para buscar arte");
        }
        InvalidateRect(hwnd_,nullptr,FALSE);
        return;
    }
    EnsureArtworkClass();
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const LONG workWidth=work.right-work.left;
    const LONG workHeight=work.bottom-work.top;
    width_=static_cast<int>(std::clamp<LONG>(workWidth*4/5,860L,1180L));
    height_=static_cast<int>(std::clamp<LONG>(workHeight*4/5,700L,900L));
    const int x=work.left+((work.right-work.left)-width_)/2;
    const int y=work.top+((work.bottom-work.top)-height_)/2;
    hwnd_=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_WINDOWEDGE,kArtworkWindowClass,
        Tr(L"Arte del álbum"),WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        x,y,width_,height_,nullptr,nullptr,g_hInstance,this);
    if(!hwnd_) return;
    SetWindowTextW(albumEdit_,metadata.album.empty()?folder.filename().c_str():metadata.album.c_str());
    SetWindowTextW(artistEdit_,metadata.artist.empty()?folder.parent_path().filename().c_str():metadata.artist.c_str());
    SetTimer(hwnd_,kRefreshTimer,kRefreshIntervalMs,nullptr);
    RefreshView();
    const auto choices=downloader_.Options(view_.artworkPart,folder_,configSnapshot_.artworkRegion,configSnapshot_.excludedArtworkRegion);
    if(choices.empty()) {
        const auto ticket=downloader_.RequestArtwork(view_.artworkPart,metadata_,folder_,configSnapshot_);
        view_.artworkStatus=ticket?std::wstring(Tr(L"Buscando opciones para "))+Tr(ArtworkPartNames[static_cast<size_t>(view_.artworkPart)])+L"...":
            Tr(L"Activa las descargas para buscar arte");
    }
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void ArtworkDialog::Close() {
    if(hwnd_) DestroyWindow(hwnd_);
}

void ArtworkDialog::EnsureBackBuffer(HDC reference,int width,int height) {
    width=std::max(1,width); height=std::max(1,height);
    if(backDc_ && backBitmap_ && backWidth_==width && backHeight_==height) return;
    DestroyBackBuffer();
    backDc_=CreateCompatibleDC(reference);
    if(!backDc_) return;
    backBitmap_=CreateCompatibleBitmap(reference,width,height);
    if(!backBitmap_) { DeleteDC(backDc_); backDc_=nullptr; return; }
    backOldBitmap_=static_cast<HBITMAP>(SelectObject(backDc_,backBitmap_));
    backWidth_=width; backHeight_=height;
}

void ArtworkDialog::DestroyBackBuffer() {
    if(backDc_ && backOldBitmap_) SelectObject(backDc_,backOldBitmap_);
    if(backBitmap_) DeleteObject(backBitmap_);
    if(backDc_) DeleteDC(backDc_);
    backDc_=nullptr; backBitmap_=nullptr; backOldBitmap_=nullptr;
    backWidth_=backHeight_=0;
}

RECT ArtworkDialog::CropImageRect() const {
    if(!cropImage_ || !cropImage_->GetWidth() || !cropImage_->GetHeight()) return {};
    const float fit=std::min(float(std::max(100,width_-100))/float(cropImage_->GetWidth()),
        float(std::max(100,height_-185))/float(cropImage_->GetHeight()));
    const int w=std::max(1,int(std::lround(cropImage_->GetWidth()*fit)));
    const int h=std::max(1,int(std::lround(cropImage_->GetHeight()*fit)));
    const int x=(width_-w)/2,y=62+(std::max(100,height_-185)-h)/2;
    return {x,y,x+w,y+h};
}

void ArtworkDialog::MoveCropCenter(int x,int y) {
    if(!cropImage_) return;
    const RECT rect=CropImageRect();
    const float w=float(rect.right-rect.left),h=float(rect.bottom-rect.top);
    if(w<=0 || h<=0) return;
    const float edgeX=cropDraft_.radius*std::min(w,h)/w;
    const float edgeY=cropDraft_.radius*std::min(w,h)/h;
    cropDraft_.centerX=std::clamp((x-rect.left)/w,edgeX,1.0f-edgeX);
    cropDraft_.centerY=std::clamp((y-rect.top)/h,edgeY,1.0f-edgeY);
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void ArtworkDialog::ScaleCrop(float factor) {
    if(!cropImage_) return;
    const float w=float(cropImage_->GetWidth()),h=float(cropImage_->GetHeight());
    const float shortSide=std::min(w,h);
    const float limit=std::min({cropDraft_.centerX*w,(1.0f-cropDraft_.centerX)*w,
        cropDraft_.centerY*h,(1.0f-cropDraft_.centerY)*h})/shortSide;
    cropDraft_.radius=std::clamp(cropDraft_.radius*factor,0.08f,std::max(0.08f,limit));
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void ArtworkDialog::DrawCropEditor(HDC dc) {
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush background(Gdiplus::Color(255,18,21,26));
    g.FillRectangle(&background,0,0,width_,height_);
    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font title(&family,16),body(&family,11);
    Gdiplus::SolidBrush textBrush(Gdiplus::Color(255,235,240,245));
    g.DrawString(Tr(L"Recortar imagen del CD"),-1,&title,Gdiplus::PointF(26,17),&textBrush);
    g.DrawString(Tr(L"Arrastra el círculo para centrarlo. Usa la rueda del ratón para ajustar el tamaño."),
        -1,&body,Gdiplus::PointF(26,43),&textBrush);
    if(cropImage_) {
        const RECT rect=CropImageRect();
        const float w=float(rect.right-rect.left),h=float(rect.bottom-rect.top);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.DrawImage(cropImage_.get(),Gdiplus::RectF(float(rect.left),float(rect.top),w,h));
        const float cx=rect.left+cropDraft_.centerX*w,cy=rect.top+cropDraft_.centerY*h;
        const float radius=cropDraft_.radius*std::min(w,h);
        Gdiplus::Region shade(Gdiplus::RectF(float(rect.left),float(rect.top),w,h));
        Gdiplus::GraphicsPath opening;
        opening.AddEllipse(cx-radius,cy-radius,radius*2,radius*2);
        shade.Exclude(&opening);
        Gdiplus::SolidBrush dim(Gdiplus::Color(155,8,12,18));
        g.FillRegion(&dim,&shade);
        Gdiplus::Pen outer(Gdiplus::Color(255,245,250,255),2.0f);
        Gdiplus::Pen inner(Gdiplus::Color(235,135,214,255),1.5f);
        g.DrawEllipse(&outer,cx-radius,cy-radius,radius*2,radius*2);
        g.DrawEllipse(&inner,cx-radius*0.12f,cy-radius*0.12f,radius*0.24f,radius*0.24f);
    }
    const int buttonY=height_-70;
    auto button=[&](int x,const wchar_t* label) {
        Gdiplus::SolidBrush fill(Gdiplus::Color(255,39,55,69));
        g.FillRectangle(&fill,x,buttonY,140,36);
        g.DrawString(label,-1,&body,Gdiplus::PointF(float(x+17),float(buttonY+8)),&textBrush);
    };
    button(width_/2-220,Tr(L"Restablecer"));
    button(width_/2-70,Tr(L"Aplicar recorte"));
    button(width_/2+80,Tr(L"Cancelar"));
    g.DrawString(Tr(L"Las guías muestran el borde del CD y el agujero central; el recorte se aplicará al original descargado."),
        -1,&body,Gdiplus::PointF(26,float(height_-107)),&textBrush);
}

void ArtworkDialog::InvalidateGalleryArea(bool previews,bool tiles,bool status) {
    if(!hwnd_) return;
    RECT client{}; GetClientRect(hwnd_,&client);
    if(previews) { RECT r{0,48,client.right,208}; InvalidateRect(hwnd_,&r,FALSE); }
    if(tiles) { RECT r{0,214,client.right,std::max<LONG>(214L,client.bottom-86L)}; InvalidateRect(hwnd_,&r,FALSE); }
    if(status) { RECT r{0,190,client.right,client.bottom-105}; InvalidateRect(hwnd_,&r,FALSE); }
}

void ArtworkDialog::LayoutSearch() {
    if(!albumEdit_) return;
    const int left=std::max(12,(width_-740)/2);
    const int field=std::max(90,(std::min(width_-24,740)-238)/2);
    const int second=left+field+66;
    MoveWindow(albumEdit_,left+54,12,field,27,TRUE);
    MoveWindow(artistEdit_,second+57,12,field,27,TRUE);
    MoveWindow(searchButton_,second+field+69,11,104,29,TRUE);
    for(HWND control:{albumEdit_,artistEdit_,searchButton_}) ShowWindow(control,cropMode_?SW_HIDE:SW_SHOW);
}

void ArtworkDialog::Search() {
    if(view_.searchingArtwork) {
        downloader_.CancelArtworkSearch(folder_,view_.artworkPart);
        view_.searchingArtwork=hadLiveStatus_=false;
        view_.artworkStatus=Tr(L"Búsqueda detenida");
        SetWindowTextW(searchButton_,Tr(L"Buscar"));
    } else {
        wchar_t album[513]{},artist[513]{};
        GetWindowTextW(albumEdit_,album,513);
        GetWindowTextW(artistEdit_,artist,513);
        ArtworkSearchTerms terms{Trim(album),Trim(artist)};
        if(terms.album.empty() || terms.artist.empty()) {
            SetFocus(terms.album.empty()?albumEdit_:artistEdit_);
            view_.artworkStatus=Tr(L"Escribe el álbum y el artista.");
            return;
        }
        if(terms.album==Trim(metadata_.album) && terms.artist==Trim(metadata_.artist)) terms={};
        const auto ticket=downloader_.RequestMusicBrainzArtwork(view_.artworkPart,metadata_,folder_,configSnapshot_,std::move(terms));
        view_.artworkStatus=ticket?Tr(L"Buscando arte…"):Tr(L"Activa las descargas en Ajustes.");
        view_.bookletPage=0;
        view_.galleryRequestedPage=-1;
    }
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void ArtworkDialog::UpdateTitle() {
    if(!hwnd_) return;
    std::wstring title=Tr(L"Arte del álbum");
    if(!metadata_.album.empty()) title+=L" — "+metadata_.album;
    const int length=GetWindowTextLengthW(hwnd_);
    std::wstring current(static_cast<size_t>(std::max(0,length))+1,L'\0');
    if(length>0) GetWindowTextW(hwnd_,current.data(),length+1);
    current.resize(static_cast<size_t>(std::max(0,length)));
    if(current!=title) SetWindowTextW(hwnd_,title.c_str());
}

void ArtworkDialog::RefreshView(bool requestPage) {
    if(!hwnd_ || folder_.empty()) return;
    configSnapshot_=config_->Snapshot();
    const auto galleryRevision=downloader_.Revision();
    const auto choices=downloader_.Options(view_.artworkPart,folder_,configSnapshot_.artworkRegion,configSnapshot_.excludedArtworkRegion);
    const auto local=downloader_.ResolveLocal(folder_,configSnapshot_);
    const auto& current=ArtworkForPart(local,view_.artworkPart);
    view_.currentArtwork=current?*current:std::filesystem::path{};
    view_.hasTray=local.tray.has_value();
    for(size_t i=0;i<view_.hasArtwork.size();++i)
        view_.hasArtwork[i]=ArtworkForPart(local,static_cast<ArtworkPart>(i)).has_value();
    BackColorCorrection backCorrection{};
    view_.backColorCorrected=local.back && LoadSavedBackColorCorrection(*local.back,backCorrection);
    std::vector<std::filesystem::path> freshThumbs;
    std::vector<std::wstring> freshLabels;
    std::vector<int8_t> freshBarcodes(choices.size(),-1);
    freshThumbs.reserve(choices.size()); freshLabels.reserve(choices.size());
    for(const auto& item:choices) { freshThumbs.push_back(item.thumbnail); freshLabels.push_back(item.label); }

    const ULONGLONG now=GetTickCount64();
    const bool candidateListChanged=freshThumbs!=view_.bookletThumbnails ||
        freshLabels!=view_.bookletLabels || freshBarcodes!=view_.bookletBarcodes;
    const bool commitCandidates=requestPage || view_.bookletThumbnails.empty() ||
        (candidateListChanged && (lastVisualCommit_==0 || now-lastVisualCommit_>=kVisualBatchMs));
    if(commitCandidates) {
        view_.bookletThumbnails=std::move(freshThumbs);
        view_.bookletLabels=std::move(freshLabels);
        view_.bookletBarcodes=std::move(freshBarcodes);
        view_.bookletPage=choices.empty()?0:std::min(view_.bookletPage,int((choices.size()-1)/6));
        lastVisualCommit_=now;
    }
    view_.galleryRevision=galleryRevision;
    if(requestPage && !choices.empty() && view_.galleryRequestedPage!=view_.bookletPage) {
        downloader_.RequestGalleryPage(view_.artworkPart,folder_,configSnapshot_,view_.bookletPage);
        view_.galleryRequestedPage=view_.bookletPage;
    }
    const auto status=downloader_.Status(folder_);
    if(view_.searchingArtwork!=!status.empty()) {
        view_.searchingArtwork=!status.empty();
        SetWindowTextW(searchButton_,view_.searchingArtwork?Tr(L"Detener"):Tr(L"Buscar"));
    }
    if(!status.empty()) {
        hadLiveStatus_=true;
        view_.artworkStatus=status;
    }
    else if(waitingForSave_ && saveTicket_ && downloader_.CompletedRequest()>=saveTicket_) {
        waitingForSave_=false;
        hadLiveStatus_=false;
        view_.artworkStatus=downloader_.Result(folder_);
        if(onArtworkChanged_) onArtworkChanged_(L"", view_.artworkPart);
    } else if(hadLiveStatus_) {
        hadLiveStatus_=false;
        view_.artworkStatus=downloader_.Result(folder_);
    } else if(view_.artworkStatus.empty()) {
        const auto result=downloader_.Result(folder_); if(!result.empty()) view_.artworkStatus=result;
    }
    lastRevision_=view_.galleryRevision;
    UpdateTitle();
}

void ArtworkDialog::SwitchPart(ArtworkPart part) {
    if(part==view_.artworkPart) return;
    downloader_.CancelArtworkSearch(folder_);
    hadLiveStatus_=false;
    cropMode_=false; cropDragging_=false; cropImage_.reset();
    view_.artworkPart=part; view_.bookletPage=0; view_.galleryRequestedPage=-1;
    view_.artworkStatus.clear(); RefreshView(true);
    const auto choices=downloader_.Options(part,folder_,configSnapshot_.artworkRegion,configSnapshot_.excludedArtworkRegion);
    if(choices.empty()) {
        const auto ticket=downloader_.RequestArtwork(part,metadata_,folder_,configSnapshot_);
        view_.artworkStatus=ticket?std::wstring(Tr(L"Buscando opciones para "))+Tr(ArtworkPartNames[static_cast<size_t>(part)])+L"...":
            Tr(L"Activa las descargas para buscar arte");
    } else view_.artworkStatus=std::wstring(Tr(L"Opciones para "))+Tr(ArtworkPartNames[static_cast<size_t>(part)]);
    InvalidateRect(hwnd_,nullptr,FALSE);
}

void ArtworkDialog::SaveChanges() {
    if(folder_.empty()) return;
    bool anySelection=false,anyDeletion=false;
    for(size_t i=0;i<5;++i) { anySelection|=!view_.stagedArtworkUrls[i].empty(); anyDeletion|=view_.stagedArtworkDeletions[i]; }
    for(size_t i=0;i<5;++i) {
        if(view_.stagedArtworkUrls[i].empty()) continue;
        if(std::filesystem::path(view_.stagedArtworkUrls[i]).is_absolute()) continue;
        if(!configSnapshot_.onlineEnabled) { view_.artworkStatus=Tr(L"Activa las descargas para guardar imágenes en línea."); return; }
        const auto options=downloader_.Options(static_cast<ArtworkPart>(i),folder_,configSnapshot_.artworkRegion,configSnapshot_.excludedArtworkRegion);
        const auto& selected=view_.stagedArtworkUrls[i];
        if(std::none_of(options.begin(),options.end(),[&](const auto& option){
            return option.url==selected && std::filesystem::is_regular_file(option.thumbnail);
        })) { view_.artworkStatus=Tr(L"Una selección ya no está disponible; vuelve a elegirla"); return; }
    }
    // Guardar means the user is done browsing. Stop the current search/thumbnail
    // work before applying the chosen files so the main visualization does not
    // keep searching in the background.
    downloader_.CancelArtworkSearch(folder_);

    if(anyDeletion) {
        const auto local=downloader_.ResolveLocal(folder_,configSnapshot_);
        for(size_t i=0;i<5;++i) {
            if(!view_.stagedArtworkDeletions[i]) continue;
            const auto part=static_cast<ArtworkPart>(i);
            if(const auto& file=ArtworkForPart(local,part); recycle_[i] && file && !RecycleAlbumArtwork(*file,folder_,part==ArtworkPart::Front)) {
                view_.artworkStatus=Tr(L"No se pudo enviar una imagen a la Papelera"); return;
            }
            if(!downloader_.SetManualDeletion(folder_,part,true)) { view_.artworkStatus=Tr(L"No se pudo guardar la eliminación"); return; }
            logger_.Line(std::wstring(L"Artwork deleted from separate window: ")+ArtworkPartNames[i]);
        }
        if(onArtworkChanged_) onArtworkChanged_(L"", view_.artworkPart);
    }
    if(anySelection) {
        saveTicket_=downloader_.SelectArtworkBatch(metadata_,folder_,configSnapshot_,view_.stagedArtworkUrls,discCrop_);
        if(!saveTicket_) { view_.artworkStatus=Tr(L"No se pudo iniciar la descarga del arte elegido"); return; }
        waitingForSave_=true;
        logger_.Line(L"Artwork save started from separate window; closing selector");
    } else if(anyDeletion) {
        logger_.Line(L"Artwork deletion applied from separate window; closing selector");
    }
    view_.stagedArtworkUrls={}; view_.stagedArtworkThumbnails={}; view_.stagedArtworkDeletions={};
    Close();
}

void ArtworkDialog::HandleClick(int x,int y) {
    RECT rc{}; GetClientRect(hwnd_,&rc); const int width=rc.right,height=rc.bottom;
    if(cropMode_) {
        const int buttonY=height-70;
        if(y>=buttonY && y<buttonY+36) {
            if(x>=width/2-220 && x<width/2-80) {
                cropDraft_={}; cropDraft_.radius=0.48f;
            } else if(x>=width/2-70 && x<width/2+70) {
                discCrop_=cropDraft_; discCrop_.enabled=true;
                cropMode_=false; cropImage_.reset();
                view_.artworkStatus=Tr(L"Recorte de CD pendiente: pulsa Guardar para aplicarlo");
            } else if(x>=width/2+80 && x<width/2+220) {
                cropMode_=false; cropImage_.reset();
            }
            InvalidateRect(hwnd_,nullptr,FALSE);
        }
        return;
    }
    for(size_t i=0;i<ArtworkSections(width,height).size();++i) {
        const auto sections=ArtworkSections(width,height);
        if(sections[i].Contains(x,y)) { SwitchPart(static_cast<ArtworkPart>(i)); return; }
    }
    const auto choices=downloader_.Options(view_.artworkPart,folder_,configSnapshot_.artworkRegion,configSnapshot_.excludedArtworkRegion);
    const auto tiles=BookletTiles(width,height);
    for(size_t i=0;i<tiles.size();++i) if(tiles[i].Contains(x,y)) {
        const size_t index=size_t(view_.bookletPage)*6+i;
        if(index<choices.size() && std::filesystem::is_regular_file(choices[index].thumbnail)) {
            const auto part=static_cast<size_t>(view_.artworkPart);
            if(view_.artworkPart==ArtworkPart::Disc && view_.stagedArtworkUrls[part]!=choices[index].url)
                discCrop_={};
            view_.stagedArtworkUrls[part]=choices[index].url;
            view_.stagedArtworkThumbnails[part]=choices[index].thumbnail;
            view_.stagedArtworkDeletions[part]=false;
            recycle_[part]=false;
            view_.artworkStatus=Tr(L"Selección pendiente: pulsa Guardar para aplicar los cambios");
            InvalidateRect(hwnd_,nullptr,FALSE);
        }
        return;
    }
    for(const auto& action:ArtworkGalleryActions(width,height)) if(action.Contains(x,y)) {
        switch(action.action) {
        case ViewAction::ChooseArtwork: {
            wchar_t path[32768]{};
            OPENFILENAMEW picker{};
            picker.lStructSize=sizeof(picker);
            picker.hwndOwner=hwnd_;
            std::wstring filter=Tr(L"Imágenes");
            constexpr wchar_t extensions[]=L"\0*.jpg;*.jpeg;*.png;*.bmp\0";
            filter.append(extensions,std::size(extensions)-1);
            picker.lpstrFilter=filter.c_str();
            picker.lpstrFile=path;
            picker.nMaxFile=std::size(path);
            picker.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(!GetOpenFileNameW(&picker)) break;
            Gdiplus::Bitmap image(path);
            if(image.GetLastStatus()!=Gdiplus::Ok || !image.GetWidth() || !image.GetHeight()) {
                view_.artworkStatus=Tr(L"No se pudo abrir la imagen.");
                break;
            }
            const auto part=static_cast<size_t>(view_.artworkPart);
            view_.stagedArtworkUrls[part]=path;
            view_.stagedArtworkThumbnails[part]=path;
            view_.stagedArtworkDeletions[part]=false;
            recycle_[part]=false;
            if(view_.artworkPart==ArtworkPart::Disc) discCrop_={};
            view_.artworkStatus=Tr(L"Imagen elegida. Pulsa Guardar cambios para aplicarla.");
            break;
        }
        case ViewAction::RemoveArtworkPart: {
            const auto part=static_cast<size_t>(view_.artworkPart);
            HMENU menu=CreatePopupMenu();
            if(!menu) break;
            AppendMenuW(menu,MF_STRING,1,Tr(L"Quitar de la escena"));
            AppendMenuW(menu,MF_STRING,2,Tr(L"Volver a usar esta imagen"));
            AppendMenuW(menu,MF_STRING,3,Tr(L"Quitar las cinco imágenes de la escena"));
            AppendMenuW(menu,MF_STRING,5,Tr(L"Abrir carpeta del álbum"));
            AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
            AppendMenuW(menu,view_.currentArtwork.parent_path()==folder_?MF_STRING:MF_GRAYED,4,Tr(L"Enviar copia local a la papelera…"));
            POINT at{action.x,action.y};
            ClientToScreen(hwnd_,&at);
            const auto choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_BOTTOMALIGN,at.x,at.y,0,hwnd_,nullptr);
            DestroyMenu(menu);
            if(!choice) break;
            if(choice==5) {
                OpenUrl(folder_.wstring());
                break;
            }
            if(choice==2) {
                downloader_.SetManualDeletion(folder_,view_.artworkPart,false);
                view_.stagedArtworkDeletions[part]=false;
                recycle_[part]=false;
                if(onArtworkChanged_) onArtworkChanged_(L"", view_.artworkPart);
                RefreshView();
                break;
            }
            if(choice==4 && MessageBoxW(hwnd_,Tr(L"Al guardar, la copia de la carpeta del visualizador irá a la papelera."),
                Tr(L"Enviar a la papelera"),MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) break;
            for(size_t i=0;i<5;++i) if(choice==3 || i==part) {
                recycle_[i]=choice==4;
                view_.stagedArtworkDeletions[i]=true;
                view_.stagedArtworkUrls[i].clear();
                view_.stagedArtworkThumbnails[i].clear();
            }
            view_.artworkStatus=choice==4?Tr(L"Enviar a la papelera al guardar"):Tr(L"Quitar de la escena al guardar");
            break;
        }
        case ViewAction::PinMusicBrainz: {
            HMENU menu=CreatePopupMenu();
            if(!menu) break;
            AppendMenuW(menu,MF_STRING,3,Tr(L"Abrir en MusicBrainz"));
            AppendMenuW(menu,MF_STRING,1,Tr(L"Pegar enlace de MusicBrainz"));
            AppendMenuW(menu,MF_STRING,2,Tr(L"Volver a identificación automática"));
            POINT at{action.x,action.y};
            ClientToScreen(hwnd_,&at);
            const UINT choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_BOTTOMALIGN,at.x,at.y,0,hwnd_,nullptr);
            DestroyMenu(menu);
            if(!choice) break;
            if(choice==3) {
                auto url=downloader_.MusicBrainzPage(folder_,&metadata_);
                if(url.empty()) url=L"https://musicbrainz.org/search?type=release&query="+
                    HttpClient::UrlEncode(metadata_.artist+L" "+metadata_.album);
                OpenUrl(url);
                break;
            }
            std::wstring url;
            if(choice==1 && OpenClipboard(hwnd_)) {
                if(const auto handle=GetClipboardData(CF_UNICODETEXT)) {
                    if(const auto* data=static_cast<const wchar_t*>(GlobalLock(handle))) {
                        const std::wstring_view text(data,std::min<size_t>(512,GlobalSize(handle)/sizeof(wchar_t)));
                        const auto end=text.find(L'\0');
                        if(end!=std::wstring_view::npos) url.assign(text.substr(0,end));
                        GlobalUnlock(handle);
                    }
                }
                CloseClipboard();
            }
            if((choice==1 && Trim(url).empty()) || !downloader_.SetMusicBrainzOverride(folder_,std::move(url))) {
                view_.artworkStatus=Tr(L"Copia un enlace de una edición o álbum de MusicBrainz");
                break;
            }
            downloader_.RequestArtwork(view_.artworkPart,metadata_,folder_,configSnapshot_);
            view_.galleryRequestedPage=-1;
            view_.artworkStatus=choice==1?Tr(L"Coincidencia fijada; buscando arte"):Tr(L"Identificación automática restaurada");
            break; }
        case ViewAction::CorrectBackColor: {
            const auto local=downloader_.ResolveLocal(folder_,configSnapshot_);
            if(view_.artworkPart==ArtworkPart::Disc) {
                const auto& thumbnail=view_.stagedArtworkThumbnails[static_cast<size_t>(ArtworkPart::Disc)];
                if(thumbnail.empty()) { view_.artworkStatus=Tr(L"Elige primero una imagen de CD"); break; }
                auto preview=std::make_unique<Gdiplus::Bitmap>(thumbnail.c_str());
                if(preview->GetLastStatus()!=Gdiplus::Ok || !preview->GetWidth() || !preview->GetHeight()) {
                    view_.artworkStatus=Tr(L"No se pudo abrir la vista previa del CD"); break;
                }
                cropImage_=std::move(preview);
                cropDraft_=discCrop_.enabled?discCrop_:DiscCrop{};
                cropMode_=true;
                break;
            }
            if(view_.artworkPart==ArtworkPart::Tray) {
                if(local.tray) { view_.artworkStatus=Tr(L"La bandeja ya tiene imagen"); break; }
                COLORREF selected{};
                if(!ChooseTrayColor(hwnd_,folder_,selected)) break;
                if(!SaveManualTrayFallbackColor(folder_,selected)) {
                    view_.artworkStatus=Tr(L"No se pudo guardar el color del tray");
                    break;
                }
                view_.artworkStatus=Tr(L"Color de bandeja actualizado");
                logger_.Line(L"Tray fallback colour changed from artwork window: "+folder_.wstring());
                if(onArtworkChanged_) onArtworkChanged_(view_.artworkStatus, view_.artworkPart);
                break;
            }
            if(view_.artworkPart!=ArtworkPart::Back) break;
            if(!local.back) { view_.artworkStatus=Tr(L"No hay contraportada"); break; }
            BackColorCorrection saved{};
            if(LoadSavedBackColorCorrection(*local.back,saved)) {
                if(!DisableAutomaticBackColorCorrection(*local.back)) {
                    view_.artworkStatus=Tr(L"No se pudo desactivar la corrección de color");
                    break;
                }
                view_.backColorCorrected=false;
                view_.artworkStatus=Tr(L"Corrección de la contraportada desactivada");
                logger_.Line(L"Back color correction disabled from artwork window: "+local.back->wstring());
            } else {
                if(!ClearAutomaticBackColorCorrectionDisabled(*local.back)) {
                    view_.artworkStatus=Tr(L"No se pudo activar la corrección de color");
                    break;
                }
                const auto color=EnsureAutomaticBackColorCorrection(*local.back);
                if(!color.success) {
                    view_.backColorCorrected=false;
                    view_.artworkStatus=std::wstring(Tr(L"No se aplicó la corrección: "))+color.message;
                    logger_.Line(L"Back color correction enable failed from artwork window: "+color.message);
                    break;
                }
                view_.backColorCorrected=true;
                view_.artworkStatus=Tr(L"Corrección de la contraportada aplicada");
                logger_.Line(L"Back color correction enabled from artwork window: "+local.back->wstring());
            }
            if(onArtworkChanged_) onArtworkChanged_(view_.artworkStatus, view_.artworkPart);
            break; }
        default:break;
        }
        InvalidateRect(hwnd_,nullptr,FALSE); return;
    }
    const auto nav=BookletNavigation(width,height);
    if(nav[0].Contains(x,y)) { if(view_.bookletPage>0) { --view_.bookletPage; view_.galleryRequestedPage=-1; RefreshView(); InvalidateRect(hwnd_,nullptr,FALSE); } return; }
    if(nav[1].Contains(x,y)) { if(size_t(view_.bookletPage+1)*6<choices.size()) { ++view_.bookletPage; view_.galleryRequestedPage=-1; RefreshView(); InvalidateRect(hwnd_,nullptr,FALSE); } return; }
    if(nav[2].Contains(x,y)) { SaveChanges(); return; }
    if(nav[3].Contains(x,y)) {
        downloader_.CancelArtworkSearch(folder_);
        Close();
        return;
    }
}

LRESULT CALLBACK ArtworkDialog::WndProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam) {
    auto* self=reinterpret_cast<ArtworkDialog*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(message==WM_NCCREATE) {
        const auto* cs=reinterpret_cast<CREATESTRUCTW*>(lParam); self=static_cast<ArtworkDialog*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self)); if(self) self->hwnd_=hwnd;
    }
    return self?self->HandleMessage(hwnd,message,wParam,lParam):DefWindowProcW(hwnd,message,wParam,lParam);
}

LRESULT ArtworkDialog::HandleMessage(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam) {
    switch(message) {
    case WM_CREATE: {
        auto control=[&](const wchar_t* type,int id) {
            HWND c=CreateWindowW(type,L"",WS_CHILD|WS_TABSTOP|WS_VISIBLE|
                (id?BS_PUSHBUTTON:WS_BORDER|ES_AUTOHSCROLL),0,0,0,0,hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),g_hInstance,nullptr);
            SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
            if(!id) {
                SendMessageW(c,EM_SETLIMITTEXT,512,0);
                SetWindowSubclass(c,SearchInput,1,0);
            }
            return c;
        };
        albumEdit_=control(L"EDIT",0);
        artistEdit_=control(L"EDIT",0);
        searchButton_=control(L"BUTTON",kSearchButton);
        SetWindowTextW(searchButton_,Tr(L"Buscar"));
        LayoutSearch();
        return 0;
    }
    case WM_COMMAND:
        if(LOWORD(wParam)==kSearchButton) { Search(); return 0; }
        break;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize={780,680};
        return 0;
    case WM_SIZE:
        width_=LOWORD(lParam); height_=HIWORD(lParam); LayoutSearch(); DestroyBackBuffer(); InvalidateRect(hwnd,nullptr,FALSE); return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT: {
        if(cropMode_==bool(IsWindowVisible(albumEdit_))) LayoutSearch();
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(hwnd,&ps);
        EnsureBackBuffer(dc,std::max(1,width_),std::max(1,height_));
        if(backDc_) {
            if(cropMode_) DrawCropEditor(backDc_);
            else {
                ScenePose pose{}; pose.view=view_; pose.view.bookletGallery=true;
                renderer_.Render(backDc_,std::max(1,width_),std::max(1,height_),0,0,0,configSnapshot_,metadata_,pose,nullptr);
            }
            const int copyW=static_cast<int>(std::max<LONG>(0L,ps.rcPaint.right-ps.rcPaint.left));
            const int copyH=static_cast<int>(std::max<LONG>(0L,ps.rcPaint.bottom-ps.rcPaint.top));
            if(copyW>0 && copyH>0)
                BitBlt(dc,ps.rcPaint.left,ps.rcPaint.top,copyW,copyH,
                       backDc_,ps.rcPaint.left,ps.rcPaint.top,SRCCOPY);
        }
        EndPaint(hwnd,&ps); return 0; }
    case WM_LBUTTONDOWN:
        if(cropMode_) {
            const int x=GET_X_LPARAM(lParam),y=GET_Y_LPARAM(lParam);
            const RECT image=CropImageRect();
            if(x>=image.left && x<image.right && y>=image.top && y<image.bottom) {
                cropDragging_=true; SetCapture(hwnd); MoveCropCenter(x,y);
            }
            return 0;
        }
        break;
    case WM_MOUSEMOVE:
        if(cropMode_ && cropDragging_) { MoveCropCenter(GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)); return 0; }
        break;
    case WM_MOUSEWHEEL:
        if(cropMode_) {
            ScaleCrop(GET_WHEEL_DELTA_WPARAM(wParam)>0 ? 1.045f : 1.0f/1.045f);
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if(cropMode_) {
            if(wParam==VK_ESCAPE) { cropMode_=false; cropImage_.reset(); InvalidateRect(hwnd,nullptr,FALSE); }
            else if(wParam==VK_RETURN) HandleClick(width_/2,height_-52);
            else if(wParam==VK_ADD || wParam==VK_OEM_PLUS) ScaleCrop(1.045f);
            else if(wParam==VK_SUBTRACT || wParam==VK_OEM_MINUS) ScaleCrop(1.0f/1.045f);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if(cropDragging_) { cropDragging_=false; ReleaseCapture(); return 0; }
        HandleClick(GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)); return 0;
    case WM_TIMER:
        if(wParam==kRefreshTimer) {
            const auto beforeStatus=view_.artworkStatus;
            const auto beforeCurrent=view_.currentArtwork;
            const auto beforeThumbs=view_.bookletThumbnails;
            const auto beforeLabels=view_.bookletLabels;
            const auto beforeBarcodes=view_.bookletBarcodes;
            const auto beforeRevision=view_.galleryRevision;
            const bool beforeWaiting=waitingForSave_;
            const auto beforeParts=view_.hasArtwork;
            RefreshView(false);
            const bool previewsChanged=beforeCurrent!=view_.currentArtwork || beforeWaiting!=waitingForSave_ ||
                beforeParts!=view_.hasArtwork;
            const bool tilesChanged=beforeThumbs!=view_.bookletThumbnails ||
                beforeLabels!=view_.bookletLabels || beforeBarcodes!=view_.bookletBarcodes ||
                beforeRevision!=view_.galleryRevision;
            const bool statusChanged=beforeStatus!=view_.artworkStatus;
            if(previewsChanged || tilesChanged || statusChanged)
                InvalidateGalleryArea(previewsChanged,tilesChanged,statusChanged);
        }
        return 0;
    case WM_CLOSE:
        downloader_.CancelArtworkSearch(folder_);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        albumEdit_=artistEdit_=searchButton_=nullptr;
        KillTimer(hwnd,kRefreshTimer); DestroyBackBuffer(); hwnd_=nullptr; return 0;
    }
    return DefWindowProcW(hwnd,message,wParam,lParam);
}

} // namespace miau
