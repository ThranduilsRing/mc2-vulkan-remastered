//-------------------------------------------------------------------------------------------------
// MissionPicker.cpp -- see MissionPicker.h.
//-------------------------------------------------------------------------------------------------
#include "stdafx.h"
#include "AuthoredMissionState.h"
#include "resource.h"
#include "MissionPicker.h"
#include "ModPicker.h"
#include "MainFrm.h"
#include "EditorResourceFallback.h"
#include "mclib/vfs.h"
#include "mclib/file.h"
#include <chrono>
#include <cstdio>
#include <filesystem>

std::string EditorInstallPath(const char* relative);
bool EditorBackgroundLaunch();   // EditorMFC.cpp

std::string g_editorSaveTarget;
extern HSTRRES gameResourceHandle;

namespace
{
namespace fs = std::filesystem;
using namespace mc2::missions;

// The install as the game mounts it: packs, loose files and mounted mods through the one merged index.
struct VfsSource : Source
{
	std::vector<std::string> list(std::string_view dir, std::string_view ext) const override
	{
		std::vector<std::string> out;
		const std::string prefix = std::string(dir) + "/";
		for (const auto& e : mc2::vfs::enumerate(prefix, ext, true))
		{
			// A mod that is mounted shadows the key; the mod lists itself from its own folder, so keep the key only when a
			// base copy sits behind it.
			if (e.provider == mc2::vfs::Provider::Mod)
			{
				bool base = false;
				for (const auto& c : mc2::vfs::candidates(e.key)) base |= c.provider != mc2::vfs::Provider::Mod;
				if (!base) continue;
			}
			out.push_back(e.key.substr(prefix.size()));
		}
		return out;
	}
	std::optional<std::string> read(std::string_view key, size_t maxBytes = 0) const override
	{
		File file;
		if (file.open(std::string(key).c_str()) != NO_ERR) return std::nullopt;
		size_t length = file.getLength();
		if (maxBytes && length > maxBytes) length = maxBytes;
		std::string text(length, ' ');
		if (length && file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(length)) < 0) return std::nullopt;
		return text;
	}
	bool packed(std::string_view key) const override
	{
		for (const auto& c : mc2::vfs::candidates(key))
			if (c.provider == mc2::vfs::Provider::Pak || c.provider == mc2::vfs::Provider::Fst) return true;
		return false;
	}
	bool loose(std::string_view key) const override
	{
		for (const auto& c : mc2::vfs::candidates(key))
			if (c.provider == mc2::vfs::Provider::Loose) return true;
		return false;
	}
};

std::string ResourceName(unsigned long id)
{
	char buffer[1024];
	buffer[0] = '\0';
	EditorSafeLoadString(static_cast<long>(id), buffer, sizeof(buffer), gameResourceHandle);
	return buffer[0] == '<' ? std::string() : std::string(buffer);
}

fs::path InstallRoot() { return fs::path(EditorInstallPath("")); }

void SetStatus(const std::string& text)
{
	if (auto* frame = dynamic_cast<MainFrame*>(AfxGetMainWnd()))
		if (frame->m_wndStatusBar.GetSafeHwnd()) frame->m_wndStatusBar.SetPaneText(0, text.c_str());
}

// The dialog

class PickerDlg : public CDialog
{
public:
	PickerDlg(CWnd* parent, const char* preselect) : CDialog(IDD_MISSION_PICKER, parent), preselect_(preselect ? preselect : "") {}
	Mission chosen;

protected:
	std::vector<Group> groups_;
	std::vector<const Mission*> flat_;
	std::string preselect_;
	bool confirmRevert_ = false;
	CTreeCtrl tree_;
	CSize minimum_{0, 0};
	CSize client_{0, 0};
	std::string sizeFile_ = EditorInstallPath("editor_picker.ini");

	BOOL OnInitDialog() override
	{
		CDialog::OnInitDialog();
		CRect window, client;
		GetWindowRect(&window);
		GetClientRect(&client);
		minimum_ = window.Size();
		client_ = client.Size();
		const int width = GetPrivateProfileIntA("OpenMission", "Width", minimum_.cx, sizeFile_.c_str());
		const int height = GetPrivateProfileIntA("OpenMission", "Height", minimum_.cy, sizeFile_.c_str());
		SetWindowPos(nullptr, 0, 0, std::max<LONG>(width, minimum_.cx), std::max<LONG>(height, minimum_.cy), SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
		if (EditorBackgroundLaunch())
		{
			ModifyStyleEx(0, WS_EX_NOACTIVATE);
			SetWindowPos(nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
		}
		tree_.SubclassDlgItem(IDC_MP_TREE, this);
		refresh();
		return TRUE;
	}

	void OnGetMinMaxInfo(MINMAXINFO* info)
	{
		CDialog::OnGetMinMaxInfo(info);
		if (minimum_.cx) info->ptMinTrackSize = {minimum_.cx, minimum_.cy};
	}

	void OnSize(UINT type, int cx, int cy)
	{
		CDialog::OnSize(type, cx, cy);
		if (!client_.cx || type == SIZE_MINIMIZED) return;
		const int dx = cx - client_.cx, dy = cy - client_.cy;
		for (int id : {IDC_MP_TREE, IDC_MP_INFO, IDOK, IDC_MP_REVERT, IDC_MP_BROWSE, IDCANCEL})
		{
			CWnd* control = GetDlgItem(id);
			if (!control) continue;
			CRect rect;
			control->GetWindowRect(&rect);
			ScreenToClient(&rect);
			if (id == IDC_MP_TREE) { rect.right += dx; rect.bottom += dy; }
			else { rect.OffsetRect(id == IDCANCEL ? dx : 0, dy); if (id == IDC_MP_INFO) rect.right += dx; }
			control->MoveWindow(&rect);
		}
		client_ = CSize(cx, cy);
	}

	void OnDestroy()
	{
		CRect rect;
		GetWindowRect(&rect);
		WritePrivateProfileStringA("OpenMission", "Width", std::to_string(rect.Width()).c_str(), sizeFile_.c_str());
		WritePrivateProfileStringA("OpenMission", "Height", std::to_string(rect.Height()).c_str(), sizeFile_.c_str());
		CDialog::OnDestroy();
	}

	void refresh()
	{
		groups_ = MissionPicker::Scan();
		tree_.DeleteAllItems();
		flat_.clear();
		HTREEITEM select = nullptr;
		for (const Group& g : groups_)
		{
			HTREEITEM parent = tree_.InsertItem(g.name.c_str());
			for (const Mission& m : g.missions)
			{
				std::string text = m.title + "  (" + m.name + ")" + (m.overridden ? "  [edited]" : "");
				HTREEITEM item = tree_.InsertItem(text.c_str(), parent);
				tree_.SetItemData(item, flat_.size());
				if (!select && !preselect_.empty())
				{
					const std::string want = lower(preselect_);
					const auto at = want.find('@');
					if (lower(m.name) == want.substr(0, at) && (at == std::string::npos || lower(m.modId) == want.substr(at + 1))) select = item;
				}
				flat_.push_back(&m);
			}
			tree_.Expand(parent, TVE_EXPAND);
		}
		if (select) { tree_.SelectItem(select); tree_.EnsureVisible(select); }
		updateInfo();
	}

	const Mission* selected() const
	{
		HTREEITEM item = const_cast<CTreeCtrl&>(tree_).GetSelectedItem();
		if (!item) return nullptr;
		const DWORD_PTR index = const_cast<CTreeCtrl&>(tree_).GetItemData(item);
		return tree_.GetParentItem(item) && index < flat_.size() ? flat_[index] : nullptr;
	}

	void updateInfo()
	{
		const Mission* m = selected();
		confirmRevert_ = false;
		SetDlgItemText(IDC_MP_REVERT, "&Revert to shipped");
		GetDlgItem(IDOK)->EnableWindow(m != nullptr);
		GetDlgItem(IDC_MP_REVERT)->EnableWindow(m && m->overridden);
		if (!m) { SetDlgItemText(IDC_MP_INFO, "Pick a mission. Saving writes a loose copy; the shipped files are never changed."); return; }
		const std::string target = overridePath(InstallRoot(), *m, ".pak").string();
		std::string info = std::string(m->shipped ? "Shipped in a pack. " : m->modId.empty() ? "Loose file. " : "Mod file. ") +
			"Save writes: " + target;
		if (m->overridden) info += "  (edited copy in use; Revert to shipped deletes it)";
		if (!EditorFit::lastRejection.empty()) info += "  Last open failed: " + EditorFit::lastRejection;
		SetDlgItemText(IDC_MP_INFO, info.c_str());
	}

	void OnSelChanged(NMHDR*, LRESULT* result) { updateInfo(); *result = 0; }
	void OnDblClk(NMHDR*, LRESULT* result) { if (selected()) OnOK(); *result = 0; }

	void OnOK() override
	{
		const Mission* m = selected();
		if (!m) return;
		chosen = *m;
		MissionPicker::Apply(chosen);
		EndDialog(IDOK);
	}

	void OnBrowse() { EndDialog(IDC_MP_BROWSE); }

	// The confirm is in the dialog: the first click arms the button, the second deletes the loose copy.
	void OnRevert()
	{
		const Mission* m = selected();
		if (!m || !m->overridden) return;
		if (!confirmRevert_)
		{
			confirmRevert_ = true;
			SetDlgItemText(IDC_MP_REVERT, "Click again: delete my copy");
			SetDlgItemText(IDC_MP_INFO, ("Revert deletes " + overridePath(InstallRoot(), *m, ".pak").string() + " and .fit. The shipped mission is used again.").c_str());
			return;
		}
		const std::string name = m->name;
		std::error_code ec;
		// The .fit goes first: a failure after the .pak is gone would leave a shipped pak mixed with an edited fit.
		for (const char* ext : {".fit", ".pak"})
		{
			fs::remove(overridePath(InstallRoot(), *m, ext), ec);
			if (ec)
			{
				mc2::vfs::invalidate();
				const std::string error = "Revert failed: " + ec.message();
				SetStatus(error);
				refresh();   // resets the armed button; the list shows what is left
				SetDlgItemText(IDC_MP_INFO, error.c_str());
				return;
			}
		}
		mc2::vfs::invalidate();
		SetStatus("Reverted " + name + " to the shipped mission");
		std::printf("[MISSION_REVERT v1] name=%s\n", name.c_str());
		refresh();
	}

	DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(PickerDlg, CDialog)
	ON_WM_SIZE()
	ON_WM_GETMINMAXINFO()
	ON_WM_DESTROY()
	ON_NOTIFY(TVN_SELCHANGED, IDC_MP_TREE, OnSelChanged)
	ON_NOTIFY(NM_DBLCLK, IDC_MP_TREE, OnDblClk)
	ON_BN_CLICKED(IDC_MP_BROWSE, OnBrowse)
	ON_BN_CLICKED(IDC_MP_REVERT, OnRevert)
END_MESSAGE_MAP()
}  // namespace

namespace MissionPicker
{
std::vector<Group> Scan()
{
	const auto t0 = std::chrono::steady_clock::now();
	VfsSource install;
	std::vector<std::unique_ptr<DirSource>> mods;
	std::vector<Layer> layers{{"", &install}};
	std::error_code ec;
	std::vector<fs::path> dirs;
	for (fs::directory_iterator it(InstallRoot() / "mods", ec), end; !ec && it != end; it.increment(ec))
	{
		const auto id = it->path().filename().string();
		if (!id.empty() && id[0] != '.' && it->is_directory(ec)) dirs.push_back(it->path());
	}
	std::sort(dirs.begin(), dirs.end());
	for (const auto& dir : dirs)
	{
		mods.push_back(std::make_unique<DirSource>(dir));
		layers.push_back({dir.filename().string(), mods.back().get()});
	}
	auto groups = catalogue(layers, ResourceName);
	size_t count = 0;
	for (const auto& g : groups) count += g.missions.size();
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	std::printf("[MISSION_SCAN v1] groups=%zu missions=%zu mods=%zu ms=%.1f\n", groups.size(), count, mods.size(), ms);
	std::fflush(stdout);
	return groups;
}

bool Find(const std::vector<Group>& groups, const std::string& spec, Mission& out)
{
	const std::string want = lower(spec);
	const auto at = want.find('@');
	const std::string name = want.substr(0, at), mod = at == std::string::npos ? std::string() : want.substr(at + 1);
	for (const Group& g : groups)
		for (const Mission& m : g.missions)
			if (lower(m.name) == name && (at == std::string::npos || lower(m.modId) == mod)) { out = m; return true; }
	return false;
}

void Apply(const Mission& m)
{
	ModPicker::Activate(m.modId.c_str());
	g_editorPreselectMission = m.pakKey;
	g_editorSaveTarget = overridePath(InstallRoot(), m, ".pak").string();
	std::printf("[MISSION_PICK v1] name=%s mod=%s open=%s save=%s shipped=%d\n", m.name.c_str(),
		m.modId.empty() ? "-" : m.modId.c_str(), m.pakKey.c_str(), g_editorSaveTarget.c_str(), m.shipped ? 1 : 0);
	std::fflush(stdout);
}

void AnnounceSave(const char* pakPath)
{
	if (!pakPath || !pakPath[0]) return;
	std::error_code ec;
	const fs::path pak = fs::absolute(pakPath, ec);
	// The index learns the new loose files so the game's next lookup finds them ahead of the pack.
	// Windows paths compare without case (the loader lower-cases the map name).
	const std::string dataRoot = lower((InstallRoot() / "data").generic_string()) + "/";
	const std::string saved = pak.generic_string();
	std::string key;
	if (lower(saved).starts_with(dataRoot))
	{
		const fs::path rel = saved.substr(dataRoot.size());
		key = lower("data/" + rel.generic_string());
		mc2::vfs::noteWrite(key);
		fs::path fit = rel;
		fit.replace_extension(".fit");
		mc2::vfs::noteWrite(lower("data/" + fit.generic_string()));
	}
	const auto winner = key.empty() ? std::optional<mc2::vfs::Entry>() : mc2::vfs::lookup(key);
	std::printf("[MISSION_SAVE v1] path=%s winner=%s\n", pak.string().c_str(), winner ? mc2::vfs::providerName(winner->provider) : "mod-or-external");
	std::fflush(stdout);
	SetStatus("Saved to " + pak.string());
}

int Run(CWnd* parent, const char* preselect)
{
	PickerDlg dlg(parent, preselect);
	return static_cast<int>(dlg.DoModal());
}
}  // namespace MissionPicker

void EditorAnnounceSave(const char* pakPath) { MissionPicker::AnnounceSave(pakPath); }
