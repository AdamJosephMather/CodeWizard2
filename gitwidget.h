#pragma once

#include "widget.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <set>

class TextEdit;
class Button;
class Scrollbar;

class GitWidget : public Widget {
public:
	GitWidget(Widget* parent);
	void position(int x, int y, int width, int height) override;
	void render() override;
	bool on_mouse_button_event(int button, int action, int mods) override;

private:
	struct NewFile {
		std::string path, text, note;
		bool operator==(const NewFile& other) const {
			return path == other.path && text == other.text && note == other.note;
		}
	};
	struct Snapshot {
		std::atomic<bool> ready{false};
		std::string folder, status, unstaged, staged, log, error;
		std::vector<NewFile> newFiles;
	};
	TextEdit* view = nullptr;
	Widget* verticalTrack = nullptr;
	Widget* horizontalTrack = nullptr;
	Scrollbar* verticalScroll = nullptr;
	Scrollbar* horizontalScroll = nullptr;
	std::vector<Button*> buttons;
	std::shared_ptr<Snapshot> pending;
	Snapshot data;
	std::set<std::string> collapsed;
	std::vector<std::string> rowKeys;
	// Line ranges share the TextEdit's scroll position; no child editor is
	// needed for each file or hunk. Regions are ordered by their first row.
	struct Region {
		int first, end, depth, parent;
		MST::MonoString label;
	};
	std::vector<Region> regions;
	std::vector<int> gapRows;
	std::string folder;
	bool remote = false;
	bool history = false;
	std::chrono::steady_clock::time_point lastRefresh{};
	void refresh();
	void rebuild(bool preserveScroll = true);
	void renderRegions();
	int headerRowAt(int x, int y) const;
};
