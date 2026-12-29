#include "Visualization.h"
#include "BackColorCorrection.h"
#include "TrayFallbackColor.h"
#include "SceneLayout.h"
#include "SettingsDialog.h"
#include <shellapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include <numbers>

namespace miau {

namespace {
bool OpenMusicBrainzUrl(const std::wstring& url) {
    if (!url.starts_with(L"https://musicbrainz.org/")) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(),
        nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

std::wstring MusicBrainzSearchUrl(const TrackMetadata& track, const std::filesystem::path& folder) {
    const auto album = Trim(track.album).empty() ? folder.filename().wstring() : track.album;
    const auto artist = Trim(track.artist).empty() ? folder.parent_path().filename().wstring() : track.artist;
    return L"https://musicbrainz.org/search?query=" +
        HttpClient::UrlEncode(L"releasegroup:\"" + album + L"\" AND artist:\"" + artist + L"\"") +
        L"&type=release_group&method=indexed";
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

const std::optional<std::filesystem::path>& ArtworkForPart(const ArtworkPaths& art, ArtworkPart part) {
    switch (part) {
    case ArtworkPart::Front: return art.front;
    case ArtworkPart::Back: return art.back;
    case ArtworkPart::Disc: return art.disc;
    case ArtworkPart::Tray: return art.tray;
    case ArtworkPart::Booklet: return art.booklet;
    }
    return art.front;
}

bool RecycleAlbumArtwork(const std::filesystem::path& file, const std::filesystem::path& folder,
    bool embeddedFront) {
    std::error_code ec;
    // Embedded Front comes from a temporary cache and cannot be deleted here.
    if (!std::filesystem::equivalent(file.parent_path(), folder, ec) || ec)
        return embeddedFront;
    if (!std::filesystem::is_regular_file(file, ec) || ec) return false;

    std::wstring from = file.wstring();
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW operation{};
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.c_str();
    operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    return SHFileOperationW(&operation) == 0 && !operation.fAnyOperationsAborted;
}
} // namespace


JewelVisualization::~JewelVisualization() {
    if(settingsWindow_ && IsWindow(settingsWindow_)) DestroyWindow(settingsWindow_);
    if(artworkDialog_) artworkDialog_->Close();
    RemoveDoubleClickBlocker();
    ApplyExecutionState(false);
}

void JewelVisualization::ApplyExecutionState(bool keepAwake) {
    if(keepAwake==executionStateActive_) return;
    if(keepAwake) {
        const EXECUTION_STATE result=SetThreadExecutionState(
            ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
        if(result!=0) {
            executionStateActive_=true;
            logger_.Line(L"Windows power request enabled: system/display required");
        } else logger_.Line(L"Windows power request could not be enabled");
    } else {
        SetThreadExecutionState(ES_CONTINUOUS);
        if(executionStateActive_) logger_.Line(L"Windows power request released");
        executionStateActive_=false;
    }
}

LRESULT CALLBACK JewelVisualization::VisualizationSubclassProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam,UINT_PTR subclassId,DWORD_PTR refData) {
    auto* self=reinterpret_cast<JewelVisualization*>(refData);
    if(self) {
        if(message==WM_LBUTTONDOWN) {
            const DWORD now=GetTickCount();
            POINT point{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            const int maxX=GetSystemMetrics(SM_CXDOUBLECLK);
            const int maxY=GetSystemMetrics(SM_CYDOUBLECLK);
            const bool recent=self->lastLeftClickTick_!=0 &&
                now-self->lastLeftClickTick_<=GetDoubleClickTime();
            const bool nearby=std::abs(point.x-self->lastLeftClickPoint_.x)<=maxX &&
                std::abs(point.y-self->lastLeftClickPoint_.y)<=maxY;
            if(recent && nearby) {
                // AIMP begins its fullscreen transition on the second button-down,
                // before WM_LBUTTONDBLCLK is dispatched. Consume that second click
                // completely so the host never starts the fullscreen animation.
                self->lastLeftClickTick_=0;
                self->lastLeftClickPoint_={LONG_MIN,LONG_MIN};
                self->suppressLeftButtonUp_=true;
                return 0;
            }
            self->lastLeftClickTick_=now;
            self->lastLeftClickPoint_=point;
        } else if(message==WM_LBUTTONUP && self->suppressLeftButtonUp_) {
            self->suppressLeftButtonUp_=false;
            return 0;
        } else if(message==WM_LBUTTONDBLCLK) {
            self->lastLeftClickTick_=0;
            self->lastLeftClickPoint_={LONG_MIN,LONG_MIN};
            self->suppressLeftButtonUp_=true;
            return 0;
        }
    }
    if(message==WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd,VisualizationSubclassProc,subclassId);
        if(self && self->visualizationWindow_==hwnd) {
            self->visualizationWindow_=nullptr;
            self->doubleClickBlockerInstalled_=false;
            self->lastLeftClickTick_=0;
            self->lastLeftClickPoint_={LONG_MIN,LONG_MIN};
            self->suppressLeftButtonUp_=false;
        }
    }
    return DefSubclassProc(hwnd,message,wParam,lParam);
}

void JewelVisualization::RemoveDoubleClickBlocker() {
    if(doubleClickBlockerInstalled_ && visualizationWindow_ && IsWindow(visualizationWindow_))
        RemoveWindowSubclass(visualizationWindow_,VisualizationSubclassProc,reinterpret_cast<UINT_PTR>(this));
    visualizationWindow_=nullptr;
    doubleClickBlockerInstalled_=false;
    lastLeftClickTick_=0;
    lastLeftClickPoint_={LONG_MIN,LONG_MIN};
    suppressLeftButtonUp_=false;
}

void JewelVisualization::UpdateDoubleClickBlocker(HDC dc,bool enabled) {
    if(!enabled) { RemoveDoubleClickBlocker(); return; }
    HWND window=dc?WindowFromDC(dc):nullptr;
    if(!window) return;
    if(doubleClickBlockerInstalled_ && visualizationWindow_==window && IsWindow(window)) return;
    RemoveDoubleClickBlocker();
    if(SetWindowSubclass(window,VisualizationSubclassProc,reinterpret_cast<UINT_PTR>(this),reinterpret_cast<DWORD_PTR>(this))) {
        visualizationWindow_=window;
        doubleClickBlockerInstalled_=true;
        logger_.Line(L"AIMP visualization window subclass installed");
    }
}

void JewelVisualization::EnforceWindowedVisualization(bool blockFullscreen) {
    if(!blockFullscreen || doubleClickBlockerInstalled_) return;
    const auto now=std::chrono::steady_clock::now();
    if(now<nextFullscreenCheck_) return;
    nextFullscreenCheck_=now+std::chrono::milliseconds(120);
    HWND remote=FindWindowA(AIMPRemoteAccessClass,nullptr);
    if(!remote) return;
    const LRESULT fullscreen=SendMessageW(remote,WM_AIMP_PROPERTY,
        AIMP_RA_PROPERTY_VISUAL_FULLSCREEN | AIMP_RA_PROPVALUE_GET,0);
    if(fullscreen!=0) {
        SendMessageW(remote,WM_AIMP_PROPERTY,
            AIMP_RA_PROPERTY_VISUAL_FULLSCREEN | AIMP_RA_PROPVALUE_SET,0);
        logger_.Line(L"AIMP fullscreen visualization blocked");
    }
}
JewelVisualization::JewelVisualization(IAIMPCore* core, std::shared_ptr<ConfigStore> config)
    : core_(core), config_(std::move(config)), trackReader_(core), onlineDownloader_(core) {
    artworkDialog_=std::make_unique<ArtworkDialog>(onlineDownloader_,config_,logger_,[this](const std::wstring& status, ArtworkPart part){
        loadedDownloadRevision_=0;
        if(!status.empty() && part==ArtworkPart::Back) {
            d3dRenderer_.ReloadBackArtwork();
            d3dRenderer_.ReloadTrayFallbackColor();
        } else if(!status.empty() && part==ArtworkPart::Tray) {
            d3dRenderer_.ReloadTrayFallbackColor();
        }
        if(!status.empty()) {
            view_.artworkStatus=status;
            artworkStatusTouched_=std::chrono::steady_clock::now();
        }
    });
    if (core_) core_->AddRef();
    QueryPerformanceFrequency(&qpcFrequency_);
    QueryPerformanceCounter(&lastQpc_);
    lastTrackPoll_ = std::chrono::steady_clock::now() - std::chrono::seconds(1);
}

HRESULT WINAPI JewelVisualization::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IAIMPExtensionEmbeddedVisualization) {
        *ppv = static_cast<IAIMPExtensionEmbeddedVisualization*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

ULONG WINAPI JewelVisualization::AddRef() {
    return ++refs_;
}

ULONG WINAPI JewelVisualization::Release() {
    const ULONG value = --refs_;
    if (value == 0) {
        if (core_) {
            core_->Release();
            core_ = nullptr;
        }
        delete this;
    }
    return value;
}

int WINAPI JewelVisualization::GetFlags() {
    return AIMP_VISUAL_FLAGS_NOT_SUSPEND|AIMP_VISUAL_FLAGS_RQD_DATA_SPECTRUM|
        AIMP_VISUAL_FLAGS_RQD_DATA_WAVEFORM;
}

HRESULT WINAPI JewelVisualization::GetMaxDisplaySize(int* width, int* height) {
    if (!width || !height) return E_POINTER;
    *width = 0;
    *height = 0;
    return E_NOTIMPL;
}

HRESULT WINAPI JewelVisualization::GetName(IAIMPString** value) {
    if (!value || !core_) return E_POINTER;
    *value = nullptr;
    HRESULT hr = core_->CreateObject(IID_IAIMPString, reinterpret_cast<void**>(value));
    if (FAILED(hr) || !*value) return FAILED(hr) ? hr : E_FAIL;

    static wchar_t kName[] = L"DiscScene";
    hr = (*value)->SetData(kName, static_cast<int>(wcslen(kName)));
    if (FAILED(hr)) {
        (*value)->Release();
        *value = nullptr;
    }
    return hr;
}

HRESULT WINAPI JewelVisualization::Initialize(int width, int height) {
    logger_.Line(L"Visualization Initialize " + std::to_wstring(width) + L"x" + std::to_wstring(height));
    width_ = std::max(1, width);
    height_ = std::max(1, height);
    QueryPerformanceCounter(&lastQpc_);
    currentTrack_.clear();
    currentFolder_.clear();
    currentMetadata_ = {};
    musicBrainzTicket_ = 0;
    musicBrainzFolder_.clear();
    outgoingMetadata_ = {};
    transitioning_ = false;
    transitionNeedsArtworkSwap_ = false;
    transitionArtworkSwapped_ = true;
    view_ = {};
    loadedConfigRevision_ = 0;
    loadedDownloadRevision_ = onlineDownloader_.Revision();
    renderer_.ClearArtwork();
    outgoingRenderer_.ClearArtwork();
    d3dRenderer_.Reset();
    d3dErrorLogged_=false;
    return S_OK;
}

void WINAPI JewelVisualization::Finalize() {
    if(settingsWindow_ && IsWindow(settingsWindow_)) DestroyWindow(settingsWindow_);
    settingsWindow_=nullptr;
    logger_.Line(L"Visualization Finalize");
    if(artworkDialog_) artworkDialog_->Close();
    RemoveDoubleClickBlocker();
    ApplyExecutionState(false);
    d3dRenderer_.Reset();
    renderer_.ClearArtwork();
    outgoingRenderer_.ClearArtwork();
    currentTrack_.clear();
    currentFolder_.clear();
    currentMetadata_ = {};
    musicBrainzTicket_ = 0;
    musicBrainzFolder_.clear();
    outgoingMetadata_ = {};
    transitioning_ = false;
    transitionNeedsArtworkSwap_ = false;
    transitionArtworkSwapped_ = true;
    view_ = {};
}

void WINAPI JewelVisualization::Click(int x, int y, int button) {
    if (button != AIMP_VISUAL_CLICK_BUTTON_LEFT) return;

    if (view_.bookletGallery) {
        const auto cfg = config_->Snapshot();
        const auto sections = ArtworkSections(width_, height_);
        for (size_t i = 0; i < sections.size(); ++i) {
            if (!sections[i].Contains(x, y)) continue;
            view_.artworkPart = static_cast<ArtworkPart>(i);
            view_.bookletPage = 0;
            view_.galleryRequestedPage = -1;
            const auto choices = onlineDownloader_.Options(view_.artworkPart, currentFolder_,
                cfg.artworkRegion, cfg.excludedArtworkRegion);
            if (choices.empty())
                onlineDownloader_.RequestArtwork(view_.artworkPart, currentMetadata_, currentFolder_, cfg);
            return;
        }

        const auto choices = onlineDownloader_.Options(view_.artworkPart, currentFolder_,
            cfg.artworkRegion, cfg.excludedArtworkRegion);
        const auto tiles = BookletTiles(width_, height_);
        for (size_t i = 0; i < tiles.size(); ++i) {
            if (!tiles[i].Contains(x, y)) continue;
            const size_t index = size_t(view_.bookletPage) * 6 + i;
            if (index < choices.size() && std::filesystem::is_regular_file(choices[index].thumbnail)) {
                const auto part = static_cast<size_t>(view_.artworkPart);
                view_.stagedArtworkUrls[part] = choices[index].url;
                view_.stagedArtworkThumbnails[part] = choices[index].thumbnail;
                view_.stagedArtworkDeletions[part] = false;
                view_.artworkStatus = Tr(L"Selección pendiente: pulsa Guardar para aplicar los cambios");
                artworkStatusTouched_ = std::chrono::steady_clock::now();
            }
            return;
        }

        for (const auto& action : ArtworkGalleryActions(width_, height_)) {
            if (!action.Contains(x, y)) continue;

            if (action.action == ViewAction::CheckArtwork) {
                const auto ticket = onlineDownloader_.RequestMusicBrainzArtwork(view_.artworkPart,
                    currentMetadata_, currentFolder_, cfg);
                view_.artworkStatus = ticket ? Tr(L"Buscando en MusicBrainz...") :
                    Tr(L"Activa las descargas y reproduce un álbum local");
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                view_.galleryRequestedPage = -1;
                return;
            }

            if (action.action == ViewAction::StopArtworkSearch) {
                onlineDownloader_.CancelArtworkSearch(currentFolder_,view_.artworkPart);
                view_.artworkStatus=std::wstring(Tr(L"Búsqueda de "))+
                    Tr(ArtworkPartNames[static_cast<size_t>(view_.artworkPart)])+Tr(L" detenida");
                artworkStatusTouched_=std::chrono::steady_clock::now();
                return;
            }

            if (action.action == ViewAction::RemoveArtworkPart || action.action == ViewAction::RemoveAllArtwork) {
                if (currentFolder_.empty()) {
                    view_.artworkStatus = Tr(L"Reproduce un álbum local");
                    artworkStatusTouched_ = std::chrono::steady_clock::now();
                    return;
                }
                const bool all = action.action == ViewAction::RemoveAllArtwork;
                for (size_t i = 0; i < 5; ++i) {
                    if (!all && i != static_cast<size_t>(view_.artworkPart)) continue;
                    view_.stagedArtworkDeletions[i] = true;
                    view_.stagedArtworkUrls[i].clear();
                    view_.stagedArtworkThumbnails[i].clear();
                }
                view_.artworkStatus = all ? Tr(L"Eliminar todo el arte al pulsar Guardar") :
                    std::wstring(Tr(L"Eliminar ")) + Tr(ArtworkPartNames[static_cast<size_t>(view_.artworkPart)]) +
                    Tr(L" al pulsar Guardar");
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                return;
            }

            if (action.action == ViewAction::OpenMusicBrainz) {
                if (const auto page = onlineDownloader_.MusicBrainzPage(currentFolder_, &currentMetadata_); !page.empty()) {
                    view_.artworkStatus = OpenMusicBrainzUrl(page) ?
                        Tr(L"Abriendo álbum en MusicBrainz...") : Tr(L"No se pudo abrir el navegador");
                } else {
                    musicBrainzFolder_ = currentFolder_;
                    musicBrainzTicket_ = onlineDownloader_.RequestMusicBrainzPage(
                        currentMetadata_, currentFolder_, cfg);
                    view_.artworkStatus = musicBrainzTicket_ ?
                        Tr(L"Buscando álbum en MusicBrainz...") : Tr(L"No se pudo iniciar la búsqueda");
                }
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                return;
            }

            if (action.action == ViewAction::CorrectBackColor) {
                const auto local = onlineDownloader_.ResolveLocal(currentFolder_, cfg);
                if(view_.artworkPart==ArtworkPart::Tray) {
                    if(local.tray) {
                        view_.artworkStatus=Tr(L"El Tray ya tiene arte; se mantiene transparente");
                    } else {
                        COLORREF selected{};
                        if(!ChooseTrayColor(visualizationWindow_,currentFolder_,selected)) return;
                        if(!SaveManualTrayFallbackColor(currentFolder_,selected))
                            view_.artworkStatus=Tr(L"No se pudo guardar el color del tray");
                        else {
                            d3dRenderer_.ReloadTrayFallbackColor();
                            view_.artworkStatus=Tr(L"Color del tray fallback actualizado");
                            logger_.Line(L"Tray fallback colour changed: "+currentFolder_.wstring());
                        }
                    }
                    artworkStatusTouched_=std::chrono::steady_clock::now();
                    return;
                }
                if (view_.artworkPart != ArtworkPart::Back) return;
                if (!local.back) {
                    view_.artworkStatus = Tr(L"No hay imagen Back");
                } else {
                    BackColorCorrection saved{};
                    if (LoadSavedBackColorCorrection(*local.back, saved)) {
                        if (!DisableAutomaticBackColorCorrection(*local.back)) {
                            view_.artworkStatus = Tr(L"No se pudo desactivar la corrección de color");
                        } else if (!d3dRenderer_.ReloadBackArtwork()) {
                            view_.artworkStatus = Tr(L"Se desactivó la corrección, pero no pude recargar el Back");
                        } else {
                            d3dRenderer_.ReloadTrayFallbackColor();
                            view_.backColorCorrected = false;
                            view_.artworkStatus = Tr(L"Corrección de color al Back desactivada");
                            logger_.Line(L"Back color correction disabled: " + local.back->wstring());
                        }
                    } else if (!ClearAutomaticBackColorCorrectionDisabled(*local.back)) {
                        view_.artworkStatus = Tr(L"No se pudo activar la corrección de color");
                    } else {
                        const auto color = EnsureAutomaticBackColorCorrection(*local.back);
                        if (!color.success) {
                            view_.backColorCorrected = false;
                            view_.artworkStatus = std::wstring(Tr(L"No se aplicó la corrección: ")) + color.message;
                            logger_.Line(L"Back color correction enable failed: " + color.message);
                        } else if (!d3dRenderer_.ReloadBackArtwork()) {
                            view_.artworkStatus = Tr(L"Se aplicó la corrección, pero no pude recargar el Back");
                        } else {
                            d3dRenderer_.ReloadTrayFallbackColor();
                            view_.backColorCorrected = true;
                            view_.artworkStatus = Tr(L"Corrección de color al Back aplicada");
                            logger_.Line(L"Back color correction enabled: " + local.back->wstring());
                        }
                    }
                }
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                return;
            }
        }

        const auto nav = BookletNavigation(width_, height_);
        if (nav[0].Contains(x, y)) {
            if(view_.bookletPage>0) { --view_.bookletPage; view_.galleryRequestedPage=-1; }
            return;
        }
        if (nav[1].Contains(x, y)) {
            if(size_t(view_.bookletPage+1)*6<choices.size()) {
                ++view_.bookletPage; view_.galleryRequestedPage=-1;
            }
            return;
        }
        if (nav[2].Contains(x, y)) {
            if (currentFolder_.empty()) {
                view_.artworkStatus = Tr(L"Reproduce un álbum local");
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                return;
            }

            bool anySelection = false;
            bool anyDeletion = false;
            for (size_t i = 0; i < 5; ++i) {
                anySelection |= !view_.stagedArtworkUrls[i].empty();
                anyDeletion |= view_.stagedArtworkDeletions[i];
            }

            if (anySelection && !cfg.onlineEnabled) {
                view_.artworkStatus = Tr(L"Activa las descargas para guardar el arte elegido");
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                return;
            }

            for (size_t i = 0; i < 5; ++i) {
                if (view_.stagedArtworkUrls[i].empty()) continue;
                const auto options = onlineDownloader_.Options(static_cast<ArtworkPart>(i), currentFolder_,
                    cfg.artworkRegion, cfg.excludedArtworkRegion);
                const auto& selected = view_.stagedArtworkUrls[i];
                if (std::none_of(options.begin(), options.end(), [&](const auto& option) {
                    return option.url == selected && std::filesystem::is_regular_file(option.thumbnail);
                })) {
                    view_.artworkStatus = Tr(L"Una selección ya no está disponible; vuelve a elegirla");
                    artworkStatusTouched_ = std::chrono::steady_clock::now();
                    return;
                }
            }

            if (anyDeletion) {
                const auto local = onlineDownloader_.ResolveLocal(currentFolder_, cfg);
                for (size_t i = 0; i < 5; ++i) {
                    if (!view_.stagedArtworkDeletions[i]) continue;
                    const auto part = static_cast<ArtworkPart>(i);
                    if (const auto& file = ArtworkForPart(local, part); file &&
                        !RecycleAlbumArtwork(*file, currentFolder_, part == ArtworkPart::Front)) {
                        view_.artworkStatus = Tr(L"No se pudo enviar una imagen a la Papelera");
                        artworkStatusTouched_ = std::chrono::steady_clock::now();
                        return;
                    }
                    if (!onlineDownloader_.SetManualDeletion(currentFolder_, part, true)) {
                        view_.artworkStatus = Tr(L"No se pudo guardar la eliminación del arte");
                        artworkStatusTouched_ = std::chrono::steady_clock::now();
                        return;
                    }
                    logger_.Line(std::wstring(L"Artwork deleted: ") + ArtworkPartNames[i]);
                }
                const auto updated = onlineDownloader_.ResolveLocal(currentFolder_, cfg);
                renderer_.LoadArtwork(updated);
                view_.hasBooklet = bool(updated.booklet);
                view_.hasTray = bool(updated.tray);
                loadedConfigRevision_ = cfg.revision;
                loadedDownloadRevision_ = onlineDownloader_.Revision();
            }

            if (anySelection && !onlineDownloader_.SelectArtworkBatch(currentMetadata_, currentFolder_, cfg,
                view_.stagedArtworkUrls)) {
                view_.artworkStatus = Tr(L"No se pudo iniciar la descarga del arte elegido");
                artworkStatusTouched_ = std::chrono::steady_clock::now();
                return;
            }

            view_.bookletGallery = false;
            view_.artworkStatus = anySelection ? Tr(L"Guardando el arte elegido...") :
                anyDeletion ? Tr(L"Arte enviado a la Papelera") : Tr(L"Sin cambios en el arte");
            artworkStatusTouched_ = std::chrono::steady_clock::now();
            return;
        }
        if (nav[3].Contains(x, y)) {
            view_.bookletGallery = false;
            view_.stagedArtworkUrls = {};
            view_.stagedArtworkThumbnails = {};
            view_.stagedArtworkDeletions = {};
            return;
        }
        return;
    }

    for (const auto& b : ViewButtons(width_, height_)) {
        if (!b.Contains(x, y)) continue;

        if (b.action == ViewAction::Settings) {
            if(settingsWindow_ && IsWindow(settingsWindow_)) {
                ShowWindow(settingsWindow_,SW_RESTORE);
                SetForegroundWindow(settingsWindow_);
            } else {
                settingsWindow_=SettingsDialog::ShowModeless(config_);
                if(!settingsWindow_) logger_.Line(L"Could not create visualizer settings window");
            }
            return;
        }

        if (b.action == ViewAction::ChooseArtwork) {
            if (transitioning_ || currentFolder_.empty()) return;
            if(artworkDialog_) artworkDialog_->Show(currentMetadata_,currentFolder_);
            view_.artworkStatus=Tr(L"Ventana de arte abierta");
            artworkStatusTouched_=std::chrono::steady_clock::now();
            return;
        }

        if (b.action == ViewAction::SearchMissingArtwork) {
            if (currentFolder_.empty()) return;
            const auto cfg = config_->Snapshot();
            const auto local = onlineDownloader_.ResolveLocal(currentFolder_, cfg);
            const int missing = 5 - int(bool(local.front)) - int(bool(local.back)) -
                int(bool(local.disc)) - int(bool(local.tray)) - int(bool(local.booklet));
            if (missing && cfg.onlineEnabled) {
                const auto folder = currentFolder_;
                auto terms = ArtworkDialog::PromptSearch(visualizationWindow_, currentMetadata_, folder);
                if (!terms || folder != currentFolder_) return;
                artworkCheckTicket_ = onlineDownloader_.RequestIfMissing(currentMetadata_, folder, local, cfg,
                    true, std::move(*terms));
            } else {
                artworkCheckTicket_ = 0;
            }
            artworkMissingBeforeCheck_ = missing;
            checkingArtwork_ = artworkCheckTicket_ != 0;
            refreshingArtwork_ = false;
            view_.artworkStatus = checkingArtwork_ ?
                Tr(L"Buscando solo las piezas faltantes con los filtros actuales...") :
                !artworkMissingBeforeCheck_ ? Tr(L"El álbum ya tiene las cinco imágenes") :
                Tr(L"Activa las descargas y reproduce un álbum local");
            artworkStatusTouched_ = std::chrono::steady_clock::now();
            return;
        }

        if (transitioning_) return;
        if (b.action == ViewAction::Inside && !view_.canInspectInside) return;
        if (b.action == ViewAction::Open && !(view_.active && view_.action == ViewAction::Open)) {
            openViewElapsed_ = view_.action == ViewAction::Inside && view_.active ? 1.7 : 0.0;
            openViewStartAngle_ = std::remainder(caseAngle_, 360.0);
            openViewStartLid_ = view_.lid;
        }
        manualPose_ = false;
        view_.active = true;
        view_.action = b.action;
        viewTouched_ = std::chrono::steady_clock::now();
        logger_.Line(L"Fixed view selected: " + std::to_wstring(static_cast<int>(b.action)));
        return;
    }
}

JewelVisualization::Hit JewelVisualization::HitTest(int x, int y) const {
    if (d3dRenderer_.ToolbarVisible())
        for (const auto& b : ViewButtons(width_, height_)) if (b.Contains(x, y)) return Hit::Toolbar;
    const RECT& disc = d3dRenderer_.DiscScreenRect();
    if (disc.right > disc.left) {
        const float cx = (disc.left + disc.right) * 0.5f, cy = (disc.top + disc.bottom) * 0.5f;
        const float radius = 0.42f * std::min(disc.right - disc.left, disc.bottom - disc.top);
        if (std::hypot(x - cx, y - cy) <= radius) return Hit::Disc;
    }
    const POINT p{x, y};
    if (PtInRect(&d3dRenderer_.CaseScreenRect(), p)) return Hit::Case;
    return Hit::None;
}

void JewelVisualization::ToggleCaseOpen() {
    const bool open = view_.active && (view_.action == ViewAction::Open || view_.action == ViewAction::Inside);
    manualPose_ = false;
    if (!open) {
        openViewElapsed_ = 0.0;
        openViewStartAngle_ = std::remainder(caseAngle_, 360.0);
        openViewStartLid_ = view_.lid;
        view_.action = ViewAction::Open;
    } else {
        view_.action = ViewAction::Front;
    }
    view_.active = true;
    viewTouched_ = std::chrono::steady_clock::now();
}

void JewelVisualization::PointerDown(int x, int y) {
    const Hit hit = HitTest(x, y);
    if (view_.bookletGallery || hit == Hit::Toolbar) { Click(x, y, AIMP_VISUAL_CLICK_BUTTON_LEFT); return; }
    if (hit == Hit::None || transitioning_) return;
    pointerDown_ = true;
    dragging_ = false;
    dragTarget_ = hit;
    downPoint_ = lastPoint_ = {x, y};
}

void JewelVisualization::Pointer(int x, int y) {
    d3dRenderer_.SetPointer(x, y);
    if (!pointerDown_ || x < 0) return;
    if (!dragging_ && std::abs(x - downPoint_.x) + std::abs(y - downPoint_.y) > 4) {
        dragging_ = true;
        if (dragTarget_ == Hit::Case) {
            // Take over the pose: a running Open sequence jumps to its open end state.
            if (view_.active && view_.action == ViewAction::Open) openViewElapsed_ = 2.8;
            if (!view_.active) { view_.active = true; view_.action = ViewAction::Front; }
            manualPose_ = true;
        }
    }
    if (dragging_) {
        const int dx = x - lastPoint_.x;
        if (dragTarget_ == Hit::Case) {
            caseAngle_ = std::fmod(caseAngle_ - dx * 0.45, 360.0);
            viewTouched_ = std::chrono::steady_clock::now();
        } else if (dragTarget_ == Hit::Disc) {
            const auto& rect = d3dRenderer_.DiscScreenRect();
            const double cx = (rect.left + rect.right) * 0.5;
            const double cy = (rect.top + rect.bottom) * 0.5;
            const double ax = lastPoint_.x - cx, ay = lastPoint_.y - cy;
            const double bx = x - cx, by = y - cy;
            // Near the spindle, a small movement can otherwise produce a half turn.
            if (std::hypot(ax, ay) > 8 && std::hypot(bx, by) > 8) {
                const double delta = std::atan2(ax * by - ay * bx, ax * bx + ay * by);
                discAngle_ = std::remainder(discAngle_ + delta * 180.0 / std::numbers::pi, 360.0);
            }
        }
    }
    lastPoint_ = {x, y};
}

void JewelVisualization::PointerUp(int x, int y) {
    if (!pointerDown_) return;
    if (!dragging_ && !transitioning_ && dragTarget_ == Hit::Case) ToggleCaseOpen();
    CancelPointer();
}

void JewelVisualization::CancelPointer() {
    pointerDown_ = false;
    dragging_ = false;
    dragTarget_ = Hit::None;
}

void WINAPI JewelVisualization::Resize(int newWidth, int newHeight) {
    width_ = std::max(1, newWidth);
    height_ = std::max(1, newHeight);
    // Swap-chain buffers are recreated lazily on the next Draw.
}

double JewelVisualization::DeltaSeconds() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const LONGLONG ticks = now.QuadPart - lastQpc_.QuadPart;
    lastQpc_ = now;
    if (qpcFrequency_.QuadPart <= 0) return 1.0 / 32.0;
    return Clamp(static_cast<double>(ticks) / static_cast<double>(qpcFrequency_.QuadPart), 0.0, 0.100);
}

void JewelVisualization::UpdateView(double dt) {
    const auto now = std::chrono::steady_clock::now();

    if (view_.bookletGallery) {
        view_.bookletThumbnails.clear();
        view_.bookletLabels.clear();
        const auto cfg = config_->Snapshot();
        const auto choices = onlineDownloader_.Options(view_.artworkPart, currentFolder_,
            cfg.artworkRegion, cfg.excludedArtworkRegion);
        const auto local = onlineDownloader_.ResolveLocal(currentFolder_, cfg);
        const auto& current = ArtworkForPart(local, view_.artworkPart);
        view_.currentArtwork = current ? *current : std::filesystem::path{};
        BackColorCorrection backCorrection{};
        view_.backColorCorrected = local.back && LoadSavedBackColorCorrection(*local.back, backCorrection);
        for (const auto& item : choices) {
            view_.bookletThumbnails.push_back(item.thumbnail);
            view_.bookletLabels.push_back(item.label);
        }
        view_.galleryRevision = onlineDownloader_.Revision();
        if (!choices.empty() && view_.galleryRequestedPage != view_.bookletPage) {
            onlineDownloader_.RequestGalleryPage(view_.artworkPart, currentFolder_, cfg, view_.bookletPage);
            view_.galleryRequestedPage = view_.bookletPage;
        }
        viewTouched_ = now;
    }

    const auto downloadStatus = onlineDownloader_.Status(currentFolder_);
    if (!downloadStatus.empty()) {
        view_.artworkStatus = downloadStatus;
        artworkStatusTouched_ = now;
        automaticArtworkActive_ = true;
    } else if (automaticArtworkActive_) {
        const auto result = onlineDownloader_.Result(currentFolder_);
        if (!result.empty()) {
            view_.artworkStatus = result;
            artworkStatusTouched_ = now;
        }
        automaticArtworkActive_ = false;
    }

    if (checkingArtwork_ && onlineDownloader_.CompletedRequest() >= artworkCheckTicket_) {
        const auto art = onlineDownloader_.ResolveLocal(currentFolder_, config_->Snapshot());
        const int missing = 5 - int(bool(art.front)) - int(bool(art.back)) - int(bool(art.disc)) -
            int(bool(art.booklet)) - int(bool(art.tray));
        const int found = std::max(0, artworkMissingBeforeCheck_ - missing);
        const auto detail = onlineDownloader_.Result(currentFolder_);
        view_.artworkStatus = refreshingArtwork_ ? detail :
            detail.find(L"Sin edición completa") != std::wstring::npos ? detail :
            found ? std::wstring(Tr(L"Imágenes nuevas: ")) + std::to_wstring(found) : Tr(L"No se encontró arte adicional");
        artworkStatusTouched_ = now;
        checkingArtwork_ = false;
        refreshingArtwork_ = false;
    }

    if (musicBrainzTicket_ && onlineDownloader_.CompletedRequest() >= musicBrainzTicket_) {
        musicBrainzTicket_ = 0;
        if (musicBrainzFolder_ == currentFolder_ && !currentFolder_.empty()) {
            auto page = onlineDownloader_.MusicBrainzPage(currentFolder_, &currentMetadata_);
            if (page.empty()) page = MusicBrainzSearchUrl(currentMetadata_, currentFolder_);
            view_.artworkStatus = OpenMusicBrainzUrl(page) ?
                Tr(L"Abriendo álbum en MusicBrainz...") : Tr(L"No se pudo abrir el navegador");
            artworkStatusTouched_ = now;
        }
        musicBrainzFolder_.clear();
    }

    if (!checkingArtwork_ && !view_.artworkStatus.empty() &&
        now - artworkStatusTouched_ > std::chrono::seconds(5))
        view_.artworkStatus.clear();

    // Fixed views mirror the behavior of the original renderer. The D3D mesh
    // is calibrated with the opposite front/back zero point, so the user-facing
    // targets are: front=180, back=0, spine=90. Open finishes on the exterior
    // of the fully opened case (0); Dentro then turns the open case to 180 so
    // the tray/booklet interior is actually shown.
    constexpr double kFrontAngle = 180.0;
    constexpr double kBackAngle = 0.0;
    constexpr double kSideAngle = 90.0;
    constexpr double kOpenExteriorAngle = 0.0;
    constexpr double kInsideAngle = 180.0;

    if (view_.active && now - viewTouched_ >= std::chrono::seconds(10)) {
        view_.active = false;
        manualPose_ = false;
    }

    if (view_.active && view_.action == ViewAction::Open) {
        // Same physical sequence used by the classic renderer:
        // 1) turn the CLOSED case to its front,
        // 2) open the lid around the hinge,
        // 3) rotate the OPEN case to the exterior view.
        if (manualPose_) { // the user is turning the open case by hand
            view_.lid = 1.0f;
            view_.canInspectInside = true;
            return;
        }
        openViewElapsed_ += dt;
        const double t = openViewElapsed_;
        auto angleLerp = [](double from,double to,double amount) {
            const double delta=std::remainder(to-from,360.0);
            return from+delta*amount;
        };
        if (t < 0.8) {
            const double e=TrackTransition::Ease(t,0.0,0.8);
            caseAngle_=angleLerp(openViewStartAngle_,kFrontAngle,e);
            view_.lid=openViewStartLid_*(1.0f-float(e));
        } else if (t < 1.7) {
            caseAngle_=kFrontAngle;
            view_.lid=TrackTransition::Ease(t,0.8,1.7);
        } else {
            view_.lid=1.0f;
            const double e=TrackTransition::Ease(t,1.7,2.8);
            caseAngle_=angleLerp(kFrontAngle,kOpenExteriorAngle,e);
        }
        view_.canInspectInside=view_.lid>0.98f;
        return;
    }

    if (view_.active && !manualPose_) {
        const double blend = 1.0 - std::exp(-dt * 5.0);
        auto approach = [&](double& angle, double target) {
            const double delta = std::remainder(target - angle, 360.0);
            angle += std::abs(delta) < 0.05 ? delta : delta * blend;
        };
        switch (view_.action) {
        case ViewAction::Front: approach(caseAngle_, kFrontAngle); break;
        case ViewAction::Back: approach(caseAngle_, kBackAngle); break;
        case ViewAction::Open: approach(caseAngle_, kOpenExteriorAngle); break;
        case ViewAction::Side: approach(caseAngle_, kSideAngle); break;
        case ViewAction::Inside: approach(caseAngle_, kInsideAngle); break;
        case ViewAction::Disc:
            if (dragTarget_ != Hit::Disc) approach(discAngle_, 0);
            break;
        case ViewAction::CheckArtwork:
        case ViewAction::StopArtworkSearch:
        case ViewAction::ChooseArtwork:
        case ViewAction::OpenMusicBrainz:
        case ViewAction::RemoveBooklet:
        case ViewAction::RemoveTray:
        case ViewAction::RemoveArtworkPart:
        case ViewAction::RemoveAllArtwork:
        case ViewAction::PreviousGallery:
        case ViewAction::NextGallery:
        case ViewAction::SaveGallery:
        case ViewAction::CloseGallery:
        case ViewAction::SearchMissingArtwork:
        case ViewAction::CorrectBackColor:
        case ViewAction::Settings:
            break;
        }
    }

    const float target = view_.active && (view_.action == ViewAction::Open ||
        view_.action == ViewAction::Inside) ? 1.0f : 0.0f;
    view_.lid += (target - view_.lid) * std::min(1.0f, float(dt) * 6.0f);
    if (std::abs(target - view_.lid) < 0.002f) view_.lid = target;
    view_.canInspectInside = view_.active && view_.lid > 0.98f &&
        (view_.action == ViewAction::Open || view_.action == ViewAction::Inside);
}

void JewelVisualization::RefreshArtworkIfNeeded(const ConfigSnapshot& config, bool allowTransition) {
    const auto now = std::chrono::steady_clock::now();
    const bool configChanged = loadedConfigRevision_ != config.revision;
    const uint64_t downloadRevision = onlineDownloader_.Revision();
    if (observedDownloadRevision_ != downloadRevision) {
        if (observedDownloadRevision_ == loadedDownloadRevision_) artworkBatchStarted_ = now;
        observedDownloadRevision_ = downloadRevision;
        artworkBatchChanged_ = now;
    }
    // Coalesce successive downloads; keep the transition's prepared snapshot stable.
    const bool downloadChanged = loadedDownloadRevision_ != downloadRevision && !transitioning_ &&
        (now-artworkBatchChanged_ >= std::chrono::milliseconds(600) ||
         now-artworkBatchStarted_ >= std::chrono::seconds(2));
    const bool timeToPoll = (now - lastTrackPoll_) >= std::chrono::milliseconds(400);
    if (!configChanged && !downloadChanged && !timeToPoll) return;

    if (timeToPoll) lastTrackPoll_ = now;
    if(pendingSwitchSignalAt_.time_since_epoch().count() &&
        now-pendingSwitchSignalAt_>std::chrono::seconds(2)) {
        pendingManualSwitch_=pendingNaturalSwitch_=false;
    }
    const bool signalledManual=trackReader_.ConsumeManualSwitch();
    const bool signalledNatural=trackReader_.ConsumeNaturalSwitch();
    if(signalledManual || signalledNatural) {
        pendingManualSwitch_|=signalledManual;
        pendingNaturalSwitch_|=signalledNatural;
        pendingSwitchSignalAt_=now;
    }
    const auto metadata = trackReader_.CurrentTrack();
    const std::filesystem::path nextTrack = metadata ? metadata->file : std::filesystem::path{};
    const std::filesystem::path nextFolder = nextTrack.empty() ? std::filesystem::path{} : nextTrack.parent_path();
    const bool trackChanged = nextTrack != currentTrack_;
    const bool folderChanged = nextFolder != currentFolder_;
    const bool systemFrontChanged = metadata && metadata->systemFront != currentMetadata_.systemFront;
    const bool sameAlbum = metadata && TrackTransition::SameAlbum(currentMetadata_, *metadata);
    // A system media session can fill in the album after publishing the title.
    // That changes the synthetic cache path for the same song.
    const bool sameSystemSong = metadata && nextTrack.extension() == L".track" &&
        currentTrack_.extension() == L".track" && metadata->title == currentMetadata_.title &&
        metadata->artist == currentMetadata_.artist;

    if (trackChanged && sameSystemSong) {
        pendingManualSwitch_=pendingNaturalSwitch_=false;
        currentTrack_=nextTrack;
        currentFolder_=nextFolder;
        currentMetadata_=*metadata;
    } else if (trackChanged && sameAlbum) {
        // A new song from the same album keeps the current case and CD in place.
        // This applies to both manual skipping and natural playback.
        pendingManualSwitch_=pendingNaturalSwitch_=false;
        if (transitioning_) {
            transitioning_=false;
            transitionNeedsArtworkSwap_=false;
            transitionArtworkSwapped_=true;
            d3dRenderer_.FreezeOutgoingScene(false);
        }
        currentTrack_=nextTrack;
        currentFolder_=nextFolder;
        currentMetadata_=*metadata;
        logger_.Line(L"Track changed within album; scene continues: "+nextTrack.wstring());
        if (!folderChanged && !systemFrontChanged) return;
    } else if (trackChanged) {
        d3dRenderer_.FreezeOutgoingScene(false);
        // Full put-away/take-out animation for every change, except bursts: a change
        // while one is still animating, or within 8 s of the previous change (the full
        // animation lasts 6.35 s), just cross-fades so rapid skipping stays snappy.
        const bool burst = transitioning_ || (lastTrackChange_.time_since_epoch().count() &&
            now - lastTrackChange_ < std::chrono::seconds(8));
        const bool manualSwitch = pendingManualSwitch_ || burst;
        lastTrackChange_ = allowTransition ? now : std::chrono::steady_clock::time_point{};
        pendingManualSwitch_=pendingNaturalSwitch_=false;
        musicBrainzTicket_ = 0;
        musicBrainzFolder_.clear();
        view_.active = false;
        manualPose_ = false;
        CancelPointer();
        view_.bookletGallery = false;
        view_.bookletThumbnails.clear();
        view_.bookletLabels.clear();
        checkingArtwork_ = false;
        automaticArtworkActive_ = false;
        view_.artworkStatus.clear();
        if(folderChanged && artworkDialog_ && artworkDialog_->IsOpen()) artworkDialog_->Close();

        logger_.Line(L"Track: " + nextTrack.wstring() +
            (metadata ? L" | " + metadata->artist + L" | " + metadata->album : L"") +
            L" | manual=" + std::to_wstring(manualSwitch));

        const bool canAnimateChange = allowTransition && !currentTrack_.empty() && !nextTrack.empty();
        if (canAnimateChange) {
            manualTransition_ = manualSwitch;
            outgoingMetadata_ = currentMetadata_;
            transitionStartAngle_ = std::remainder(caseAngle_, 360.0);
            transitionStart_ = now;
            transitioning_ = true;

            // The D3D renderer intentionally keeps the currently visible album art
            // until the old-scene half of the transition is finished. A different
            // album can also share the same folder and need a new fallback label.
            transitionNeedsArtworkSwap_ = true;
            transitionArtworkSwapped_ = !transitionNeedsArtworkSwap_;
            logger_.Line(L"D3D track transition start; manual=" + std::to_wstring(manualTransition_) +
                L" sameAlbum=" + std::to_wstring(sameAlbum) +
                L" artworkSwap=" + std::to_wstring(transitionNeedsArtworkSwap_));
        } else {
            transitioning_ = false;
            transitionNeedsArtworkSwap_ = false;
            transitionArtworkSwapped_ = true;
        }

        // Prepare the incoming textures while the outgoing CD returns to its tray.
        currentTrack_ = nextTrack;
        currentFolder_ = nextFolder;
        currentMetadata_ = metadata ? *metadata : TrackMetadata{};
    } else if (metadata) {
        currentMetadata_ = *metadata;
    } else {
        currentMetadata_ = {};
    }

    if(folderChanged || downloadChanged || configChanged) {
        wchar_t date[32]{};
        if(!currentFolder_.empty())
            GetPrivateProfileStringW(L"MusicBrainz",L"AlbumDate",L"",date,32,
                (currentFolder_/L".miau-artwork"/L"musicbrainz.ini").c_str());
        if(!date[0] && !currentFolder_.empty())
            GetPrivateProfileStringW(L"Album",L"Year",L"",date,32,
                (currentFolder_/L".miau-artwork"/L"metadata.ini").c_str());
        albumDate_=date;
    }
    if(currentMetadata_.date.empty()) currentMetadata_.date=albumDate_;
    auto requestAutomaticArtwork = [&](const ArtworkPaths& local) {
        lastAutomaticArtworkCheck_ = now;
        const auto ticket=onlineDownloader_.RequestIfMissing(*metadata,currentFolder_,local,config);
        if(ticket) {
            automaticArtworkActive_=true;
            logger_.Line(L"Automatic artwork search queued ticket="+std::to_wstring(ticket));
        }
    };
    if (configChanged || downloadChanged || folderChanged || trackChanged || systemFrontChanged) {
        if (!currentFolder_.empty()) {
            const auto library=currentMetadata_.libraryFile.parent_path();
            const auto libraryCache=currentFolder_/L".miau-artwork"/L"library";
            if(config.useLibrary && !library.empty() && (trackChanged || configChanged)) {
                const auto source=ArtworkResolver().Resolve(library,config);
                std::error_code ec;
                for(const auto part:{ArtworkPart::Front,ArtworkPart::Back,ArtworkPart::Disc,ArtworkPart::Tray,ArtworkPart::Booklet}) {
                    const auto& file=ArtworkForPart(source,part);
                    if(!file) continue;
                    std::filesystem::create_directories(libraryCache,ec);
                    if(!ec) std::filesystem::copy_file(*file,libraryCache/file->filename(),
                        std::filesystem::copy_options::update_existing,ec);
                }
            }
            ArtworkPaths local = onlineDownloader_.ResolveLocal(currentFolder_, config);
            if(config.saveBesideMusic && !library.empty()) {
                const auto existing=ArtworkResolver().Resolve(library,config);
                for(const auto part:{ArtworkPart::Front,ArtworkPart::Back,ArtworkPart::Disc,ArtworkPart::Tray,ArtworkPart::Booklet}) {
                    const auto& file=ArtworkForPart(local,part);
                    if(!file || ArtworkForPart(existing,part)) continue;
                    std::error_code ec;
                    std::filesystem::copy_file(*file,library/file->filename(),std::filesystem::copy_options::skip_existing,ec);
                    if(ec) logger_.Line(L"Could not copy artwork beside the music: "+std::to_wstring(ec.value()));
                }
            }
            view_.hasBooklet = local.booklet.has_value();
            view_.hasTray = local.tray.has_value();

            bool backCorrectionAppliedNow=false;
            if(config.backColorCorrectionEnabled && local.back && !local.back->empty()) {
                BackColorCorrection savedBackCorrection{};
                const bool hadSavedCorrection=LoadSavedBackColorCorrection(*local.back,savedBackCorrection);
                view_.backColorCorrected=hadSavedCorrection;
                if(!hadSavedCorrection && !IsAutomaticBackColorCorrectionDisabled(*local.back) &&
                   !backCorrectionTried_.contains(*local.back)) {
                    // Show everything else now; the Back joins once corrected (see Draw).
                    if(!backCorrection_.valid()) {
                        backCorrectionTried_.insert(*local.back);
                        backCorrection_=std::async(std::launch::async,[back=*local.back,log=&logger_] {
                            const bool ok=EnsureAutomaticBackColorCorrection(back).success;
                            if(ok) log->Line(L"Back color correction auto-applied in background: "+back.wstring());
                            return ok;
                        });
                    }
                    local.back.reset();
                }
            } else {
                view_.backColorCorrected=false;
            }

            // Never replace the visible old album textures before its transition
            // finishes. Download revisions are batched after the whole animation.
            const bool mayLoadVisibleArtwork = !transitioning_ || transitionArtworkSwapped_ ||
                !transitionNeedsArtworkSwap_;
            auto visibleArtwork=local;
            // Front priority: iTunes 1400 px, then MusicBrainz/local, then the Windows thumbnail.
            const bool manualFront=GetPrivateProfileIntW(L"Manual",L"Front",0,
                (currentFolder_/L".miau-artwork"/L"manual-deletions.ini").c_str())!=0;
            const bool hiddenFront=GetPrivateProfileIntW(L"Deleted",L"Front",0,
                (currentFolder_/L".miau-artwork"/L"manual-deletions.ini").c_str())!=0;
            if(!hiddenFront && !(visibleArtwork.front && (manualFront || visibleArtwork.front->parent_path()==libraryCache)) &&
               currentMetadata_.systemFront.filename()==L".miau-hires-front.jpg") {
                visibleArtwork.front=currentMetadata_.systemFront;
            } else if(!hiddenFront && !visibleArtwork.front && !currentMetadata_.systemFront.empty()) {
                visibleArtwork.front=onlineDownloader_.ResolveLocal(currentFolder_,config,currentMetadata_.systemFront).front;
            }
            if (mayLoadVisibleArtwork) {
                d3dRenderer_.LoadArtwork(visibleArtwork,&currentMetadata_,!transitioning_ && (!trackChanged || sameSystemSong));
            } else {
                prefetchedTransitionArtwork_=visibleArtwork;
                d3dRenderer_.PrefetchArtwork(visibleArtwork,&currentMetadata_);
            }

            logger_.Line(L"Artwork state: front=" + std::to_wstring(visibleArtwork.front.has_value()) +
                L" back=" + std::to_wstring(local.back.has_value()) +
                L" cd=" + std::to_wstring(local.disc.has_value()) +
                L" booklet=" + std::to_wstring(local.booklet.has_value()) +
                L" tray=" + std::to_wstring(local.tray.has_value()) +
                (mayLoadVisibleArtwork ? L"; visible" : L"; prefetched during old-scene transition") +
                L"; revision=" + std::to_wstring(downloadRevision));

            if(backCorrectionAppliedNow) {
                view_.artworkStatus=Tr(L"Corrección de color al Back aplicada");
                artworkStatusTouched_=now;
            }

            if (metadata) requestAutomaticArtwork(local);
        } else {
            d3dRenderer_.ClearArtwork();
            view_.hasBooklet = false;
            view_.hasTray = false;
        }
        loadedConfigRevision_ = config.revision;
        loadedDownloadRevision_ = downloadRevision;
    } else if (metadata && !currentFolder_.empty() && config.onlineEnabled &&
               now-lastAutomaticArtworkCheck_ >= std::chrono::seconds(2)) {
        requestAutomaticArtwork(onlineDownloader_.ResolveLocal(currentFolder_,config));
    }
}

void JewelVisualization::UpdateLyrics(bool visible,double dt) {
    const auto now = std::chrono::steady_clock::now();
    if (currentTrack_ != lyricsTrack_) {
        lyricsTrack_ = currentTrack_;
        lyricsTrackSince_ = now;
        lyricsRequested_ = false;
        lyrics_.clear();
    }
    if (lyricsFetch_.valid() && lyricsFetch_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto found = lyricsFetch_.get();
        if (lyricsFetching_ == lyricsTrack_) lyrics_ = std::move(found);
    }
    const auto where = trackReader_.Position();
    const bool known = !lyricsTrack_.empty() && where.file == lyricsTrack_ && where.seconds >= 0;
    if (known && where.duration > 0) d3dRenderer_.SetProgress(where.seconds, where.duration);
    else d3dRenderer_.SetProgress(-1.0, 0.0);
    // Wait a moment after a change: title and player position must belong to the same song.
    if (lyricsEnabled_ && known && !lyricsRequested_ && !lyricsFetch_.valid() &&
        now - lyricsTrackSince_ > std::chrono::milliseconds(1500)) {
        lyricsRequested_ = true;
        lyricsFetching_ = lyricsTrack_;
        lyricsFetch_ = std::async(std::launch::async, FetchLyrics, currentMetadata_, where);
    }
    // Hold the current layout while the next song's lyrics are being looked up.
    const bool searching = lyricsEnabled_ && !lyricsTrack_.empty() && (lyricsFetch_.valid() ||
        (!lyricsRequested_ && now - lyricsTrackSince_ < std::chrono::seconds(4)));
    const bool has = lyricsEnabled_ && known && !lyrics_.empty();
    if (has || !searching) {
        lyricsRoom += ((has ? 1.0f : 0.0f) - lyricsRoom) * std::min(1.0f, float(dt) * 4.0f);
        if (std::abs((has ? 1.0f : 0.0f) - lyricsRoom) < 0.004f) lyricsRoom = has ? 1.0f : 0.0f;
    }
    if (!has || !visible) { d3dRenderer_.SetLyrics({}, {}, {}, 0.0f); return; }
    const auto next = std::upper_bound(lyrics_.begin(), lyrics_.end(), where.seconds,
        [](double t, const LyricLine& line) { return t < line.time; });
    auto text = [](const LyricLine& line) { return line.text.empty() ? std::wstring(L"\u266a") : line.text; };
    const double since = next == lyrics_.begin() ? where.seconds : where.seconds - std::prev(next)->time;
    const auto seen = next - lyrics_.begin();
    d3dRenderer_.SetLyrics(seen >= 2 ? text(lyrics_[seen - 2]) : std::wstring{}, next == lyrics_.begin() ? L"\u266a" : text(*std::prev(next)),
        next == lyrics_.end() ? std::wstring{} : text(*next), std::clamp(float(since / 0.25), 0.0f, 1.0f));
}

void WINAPI JewelVisualization::Draw(HCANVAS dc, PAIMPVisualData data) {
    try {
        const bool minimized = !dc;
        const bool allowTransition = !minimized && !lastTickMinimized_;
        lastTickMinimized_ = minimized;
        if(minimized && transitioning_) {
            transitioning_=false;
            transitionNeedsArtworkSwap_=false;
            transitionArtworkSwapped_=true;
            d3dRenderer_.FreezeOutgoingScene(false);
            loadedConfigRevision_=0;
        }
        const ConfigSnapshot config = config_->Snapshot();
        lyricsEnabled_=config.scene.showLyrics;
        // Standalone: keep the screen awake only while music plays; AIMP's own
        // visualization window is not ours, so the fullscreen guards are gone.
        ApplyExecutionState(config.keepAwakeWhileActive && trackReader_.PlayerState()==2);
        d3dRenderer_.SetArtworkTuning(config);
        if(backCorrection_.valid() && backCorrection_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            if(backCorrection_.get()) {
                view_.artworkStatus=Tr(L"Corrección de color al Back aplicada");
                artworkStatusTouched_=std::chrono::steady_clock::now();
            }
            loadedConfigRevision_=0; // re-resolve so the Back now loads (corrected or as-is)
        }
        RefreshArtworkIfNeeded(config,allowTransition);
        d3dRenderer_.UpdateArtworkPreparation();

        const double dt = DeltaSeconds();
        if(minimized) return;
        d3dRenderer_.SetSpectrum(data,dt);
        UpdateView(dt);
        const auto now = std::chrono::steady_clock::now();
        if (config.scene.autoRotate && !transitioning_ && (!view_.active || view_.action == ViewAction::Disc))
            caseAngle_ = std::fmod(caseAngle_ - config.caseDegreesPerSecond * dt, 360.0);

        const int state = trackReader_.PlayerState();
        if (state != lastPlayerState_) {
            logger_.Line(L"Player state=" + std::to_wstring(state) +
                L" case=" + std::to_wstring(caseAngle_) + L" disc=" + std::to_wstring(discAngle_));
            lastPlayerState_ = state;
        }

        bool discOnPlayer = !transitioning_;
        if (transitioning_) {
            const double elapsed = std::chrono::duration<double>(now - transitionStart_).count();
            const auto frame = manualTransition_ ? TrackTransition::ManualAt(elapsed) : TrackTransition::At(elapsed);
            const bool beforeSwap = elapsed < TrackTransition::SwapTime(manualTransition_);
            const float activeDock = beforeSwap ? frame.oldDock : frame.newDock;
            discOnPlayer = activeDock < 0.005f;
        }
        if (config.scene.autoRotate && state == 2 && discOnPlayer && dragTarget_ != Hit::Disc &&
            (!view_.active || view_.action != ViewAction::Disc)) {
            discAngle_ = std::fmod(discAngle_ + config.discDegreesPerSecond * dt, 360.0);
        }

        // D3D11 base animation: closed jewel case rotates continuously. Fixed-view
        // buttons stop the rotation and UpdateView drives front/back/side/open smoothly.
        double d3dCaseAngle=caseAngle_;
        float d3dLidOpen=view_.lid;
        float d3dTransitionDiscDock=-1.0f;
        float d3dSceneOpacity=1.0f;
        ViewAction d3dAction=view_.active ? view_.action : ViewAction::Front;
        bool d3dActive=view_.active;
        if(config.calibrationView==1) {
            d3dCaseAngle=180.0;
            d3dLidOpen=0.0f;
            d3dAction=ViewAction::Front;
            d3dActive=true;
        } else if(config.calibrationView==2) {
            d3dCaseAngle=0.0;
            d3dLidOpen=0.0f;
            d3dAction=ViewAction::Back;
            d3dActive=true;
        } else if(config.calibrationView==3) {
            d3dCaseAngle=180.0;
            d3dLidOpen=1.0f;
            d3dAction=ViewAction::Inside;
            d3dActive=true;
        }
        auto loadTransitionArtwork=[&]() {
            if(transitionArtworkSwapped_) return;
            if(!currentFolder_.empty()) {
                const ArtworkPaths local=prefetchedTransitionArtwork_;
                d3dRenderer_.LoadArtwork(local,&currentMetadata_);
                view_.hasBooklet=local.booklet.has_value();
                view_.hasTray=local.tray.has_value();
                logger_.Line(L"D3D transition artwork swapped to "+currentFolder_.wstring());
            } else {
                d3dRenderer_.ClearArtwork();
            }
            transitionArtworkSwapped_=true;
            transitionNeedsArtworkSwap_=false;
        };

        if(transitioning_ && !view_.active) {
            double elapsed=std::chrono::duration<double>(now-transitionStart_).count();
            const double duration=manualTransition_?TrackTransition::manualDuration:TrackTransition::duration;
            const double swapTime=TrackTransition::SwapTime(manualTransition_);
            if(transitionNeedsArtworkSwap_ && !transitionArtworkSwapped_ &&
                elapsed>=swapTime && !d3dRenderer_.PrefetchedArtworkReady()) {
                // Hold just before the artwork swap while the worker prepares
                // the next album. The render loop keeps running; once ready,
                // the complete new-CD animation plays instead of being skipped.
                elapsed=swapTime-0.001;
                transitionStart_=now-std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(elapsed));
            }
            if(elapsed>=duration) {
                loadTransitionArtwork();
                transitioning_=false;
                // Front is 180 degrees in the Blender-authored D3D scene. Resume
                // normal idle rotation from a clean, closed front-facing pose.
                caseAngle_=180.0;
                d3dCaseAngle=180.0;
                d3dLidOpen=0.0f;
                d3dTransitionDiscDock=-1.0f;
                d3dSceneOpacity=1.0f;
                outgoingRenderer_.ClearArtwork();
                logger_.Line(L"D3D track transition complete");
            } else {
                const auto frame=manualTransition_?TrackTransition::ManualAt(elapsed):TrackTransition::At(elapsed);
                const bool beforeSwap=elapsed<swapTime;
                auto angleLerp=[](double from,double to,double amount) {
                    const double delta=std::remainder(to-from,360.0);
                    return from+delta*amount;
                };

                if(beforeSwap) {
                    // OLD scene. Manual changes simply fade the current case/disc.
                    // Natural changes physically open the old case, return its CD to
                    // the tray, close it, then fade it away.
                    d3dCaseAngle=manualTransition_ ? transitionStartAngle_ :
                        angleLerp(transitionStartAngle_,180.0,frame.turnToFront);
                    d3dLidOpen=frame.oldLid;
                    d3dTransitionDiscDock=frame.oldDock;
                    d3dSceneOpacity=frame.oldPresence;
                } else {
                    // Swap textures only after the old scene is gone, so the old CD
                    // can really be stored using its own artwork before the next case
                    // appears. Same-album transitions keep the existing textures.
                    loadTransitionArtwork();
                    d3dCaseAngle=180.0;
                    d3dLidOpen=frame.newLid;
                    d3dTransitionDiscDock=frame.newDock;
                    d3dSceneOpacity=frame.newPresence;
                }
            }
        }
        const bool showingOutgoing=transitioning_ && !outgoingMetadata_.file.empty() &&
            std::chrono::duration<double>(now-transitionStart_).count()<TrackTransition::SwapTime(manualTransition_);
        const TrackMetadata& displayMetadata=showingOutgoing?outgoingMetadata_:currentMetadata_;
        d3dRenderer_.FreezeOutgoingScene(showingOutgoing && manualTransition_);
        UpdateLyrics(!showingOutgoing,dt);
        if(dc && d3dRenderer_.Render(dc,width_,height_,d3dCaseAngle,discAngle_,d3dLidOpen,d3dAction,d3dActive,
            config.calibrationView==3 || view_.canInspectInside,false,d3dTransitionDiscDock,d3dSceneOpacity,view_.artworkStatus,&displayMetadata)) {
            d3dErrorLogged_=false;
            return;
        }
        if(!d3dErrorLogged_) {
            logger_.Line(L"D3D11 v0.22 ERROR: "+d3dRenderer_.LastError());
            d3dErrorLogged_=true;
        }
        if(dc) {
            RECT rc{0,0,width_,height_};
            HBRUSH bg=CreateSolidBrush(RGB(48,12,16));
            FillRect(dc,&rc,bg);
            DeleteObject(bg);
            SetBkMode(dc,TRANSPARENT);
            SetTextColor(dc,RGB(255,220,220));
            const std::wstring detail=d3dRenderer_.LastError().empty()?Tr(L"ERROR SIN DETALLE: el renderer D3D11 devolvió false."):d3dRenderer_.LastError();
            std::wstring msg=std::wstring(L"DiscScene\n\n")+Tr(L"No se pudo renderizar la escena 3D.")+L"\n\n"+detail;
            RECT textRc{32,32,width_-32,height_-32};
            DrawTextW(dc,msg.c_str(),-1,&textRc,DT_LEFT|DT_TOP|DT_WORDBREAK);
        }
        return;

        if (transitioning_) {
            const double elapsed = std::chrono::duration<double>(now - transitionStart_).count();
            const double duration = manualTransition_ ? TrackTransition::manualDuration : TrackTransition::duration;
            if (elapsed >= duration) {
                transitioning_ = false;
                caseAngle_ = 180.0;
                outgoingRenderer_.ClearArtwork();
                logger_.Line(L"Track transition complete");
            } else {
                const TransitionFrame frame = manualTransition_ ?
                    TrackTransition::ManualAt(elapsed) : TrackTransition::At(elapsed);
                Renderer& outgoing = outgoingUsesCurrent_ ? renderer_ : outgoingRenderer_;

                ScenePose oldPose;
                oldPose.lidOpen = frame.oldLid;
                oldPose.discDock = frame.oldDock;
                oldPose.sceneScale = 1.0f - 0.42f * (1.0f - frame.oldPresence);
                oldPose.sceneOpacity = std::min(1.0f, frame.oldPresence * 2.0f);
                oldPose.caseOffsetX = -width_ * 0.18f * (1.0f - frame.oldPresence);
                oldPose.discOffsetX = oldPose.caseOffsetX;
                oldPose.caseOffsetY = -height_ * 0.08f * (1.0f - frame.oldPresence);
                oldPose.discOffsetY = oldPose.caseOffsetY;

                const Renderer* backdrop = nullptr;
                if (manualTransition_ && frame.oldPresence > 0.001f) {
                    frozenRenderer_.FadeCapturedFrame(frame.oldPresence);
                    backdrop = &frozenRenderer_;
                } else if (frame.oldPresence > 0.001f) {
                    outgoing.Render(dc, width_, height_, transitionStartAngle_ * (1.0 - frame.turnToFront),
                        discAngle_, state, config, outgoingMetadata_, oldPose);
                    backdrop = &outgoing;
                }

                ScenePose newPose;
                newPose.view = view_;
                newPose.view.artworkStatus = view_.artworkStatus;
                newPose.lidOpen = frame.newLid;
                newPose.discDock = frame.newDock;
                newPose.sceneScale = 0.72f + 0.28f * frame.newPresence;
                newPose.caseOffsetX = width_ * 0.85f * (1.0f - frame.newPresence);
                newPose.discOffsetX = newPose.caseOffsetX;
                newPose.caseOffsetY = height_ * (0.08f + 0.07f * (1.0f - frame.newPresence)) *
                    (1.0f - TrackTransition::Ease(elapsed, 2.3, 3.5));
                newPose.discOffsetY = newPose.caseOffsetY;
                if (manualTransition_) {
                    newPose.sceneScale = 1.0f;
                    newPose.sceneOpacity = frame.newPresence;
                    newPose.fadePlayer = true;
                    newPose.caseOffsetX = newPose.caseOffsetY = 0;
                    newPose.discOffsetX = newPose.discOffsetY = 0;
                }
                newPose.skipPlayer = backdrop != nullptr;
                newPose.skipCase = frame.newPresence <= 0.001f;
                renderer_.Render(dc, width_, height_, 0, discAngle_, state, config,
                    currentMetadata_, newPose, backdrop);
                return;
            }
        }

        ScenePose pose;
        pose.view = view_;
        renderer_.Render(dc, width_, height_, caseAngle_, discAngle_, state, config, currentMetadata_, pose);
    } catch (...) {
        if (!drawErrorLogged_) {
            logger_.Line(L"Draw exception contained");
            drawErrorLogged_ = true;
        }
    }
}

} // namespace miau
