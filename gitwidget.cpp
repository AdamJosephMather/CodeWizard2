#include "gitwidget.h"
#include "application.h"
#include "button.h"
#include "filebackend.h"
#include "textedit.h"
#include "text_renderer.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace {
struct GitResult { bool ok = false; std::string text; };

// Invoke Git directly: paths never pass through cmd.exe or a POSIX shell.
// Bound both runtime and output so a large repository cannot stall the panel.
GitResult runGit(const std::string& folder, std::initializer_list<const char*> arguments) {
	std::vector<std::string> args{"git", "--no-pager", "--no-optional-locks", "-C", folder};
	for (auto arg : arguments) args.emplace_back(arg);
	GitResult result;
	constexpr std::size_t limit = 8 * 1024 * 1024;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
	bool aborted = false;
#ifdef _WIN32
	auto widen = [](const std::string& s) {
		int count = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
		std::wstring out(count, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), count);
		return out;
	};
	std::wstring command;
	for (const auto& arg : args) {
		command += L"\"";
		int slashes = 0;
		for (wchar_t c : widen(arg)) {
			if (c == L'\\') { ++slashes; continue; }
			command.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
			command += c;
			slashes = 0;
		}
		command.append(slashes * 2, L'\\');
		command += L"\" ";
	}
	SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
	HANDLE reader = nullptr, writer = nullptr;
	if (!CreatePipe(&reader, &writer, &security, 0)) return {false, "Cannot create Git output pipe."};
	SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0);
	HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
		&security, OPEN_EXISTING, 0, nullptr);
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdInput = input;
	startup.hStdOutput = startup.hStdError = writer;
	PROCESS_INFORMATION process{};
	BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
		CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
	CloseHandle(writer);
	if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
	if (!created) {
		CloseHandle(reader);
		return {false, "Cannot start Git. Check that git is installed and on PATH."};
	}
	CloseHandle(process.hThread);
	for (;;) {
		DWORD available = 0;
		if (!PeekNamedPipe(reader, nullptr, 0, nullptr, &available, nullptr)) break;
		if (available) {
			char buffer[16384]; DWORD count = 0;
			if (!ReadFile(reader, buffer, std::min<DWORD>(sizeof(buffer), available), &count, nullptr)) break;
			result.text.append(buffer, count);
		} else if (WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) break;
		else std::this_thread::sleep_for(std::chrono::milliseconds(10));
		if (result.text.size() > limit || std::chrono::steady_clock::now() > deadline) { aborted = true; break; }
	}
	if (aborted) TerminateProcess(process.hProcess, 1);
	WaitForSingleObject(process.hProcess, INFINITE);
	DWORD code = 1;
	GetExitCodeProcess(process.hProcess, &code);
	result.ok = code == 0 && !aborted;
	CloseHandle(reader);
	CloseHandle(process.hProcess);
#else
	int pipefd[2];
	if (pipe(pipefd) != 0) return {false, "Cannot create Git output pipe."};
	fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
	fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
	posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDERR_FILENO);
	posix_spawn_file_actions_addclose(&actions, pipefd[0]);
	posix_spawn_file_actions_addclose(&actions, pipefd[1]);
	std::vector<char*> argv;
	for (auto& arg : args) argv.push_back(arg.data());
	argv.push_back(nullptr);
	pid_t pid;
	int error = posix_spawnp(&pid, "git", &actions, nullptr, argv.data(), environ);
	posix_spawn_file_actions_destroy(&actions);
	close(pipefd[1]);
	if (error) { close(pipefd[0]); return {false, "Cannot start Git. Check that git is installed and on PATH."}; }
	fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
	for (;;) {
		char buffer[16384];
		ssize_t count = read(pipefd[0], buffer, sizeof(buffer));
		if (count > 0) result.text.append(buffer, count);
		else if (count == 0) break;
		else if (errno != EAGAIN && errno != EINTR) break;
		else std::this_thread::sleep_for(std::chrono::milliseconds(10));
		if (result.text.size() > limit || std::chrono::steady_clock::now() > deadline) { aborted = true; break; }
	}
	if (aborted) kill(pid, SIGKILL);
	close(pipefd[0]);
	int status = 0;
	pid_t waited;
	do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
	result.ok = waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 && !aborted;
#endif
	if (aborted) result.text = "Git output exceeded 8 MiB or the 15 second time limit. Use a terminal for this repository.";
	return result;
}

std::string displayPath(const std::string& path) {
	std::string out;
	for (unsigned char c : path) {
		if (c == '\n') out += "\\n";
		else if (c == '\r') out += "\\r";
		else if (c == '\t') out += "\\t";
		else if (c < 32 || c == 127) out += '?';
		else out += c;
	}
	return out;
}

// Paint only the area outside each rounded corner, preserving the text and
// background already inside the card. Match DrawRoundedRect's five segments.
void clearRegionCorners(int x, int y, int width, int height, float radius, Color* background) {
	if (radius <= 0.0f) return;
	constexpr float pi = 3.14159265358979323846f;
	glColor4f(background->r, background->g, background->b, background->a);
	for (int corner = 0; corner < 4; ++corner) {
		const bool right = corner == 1 || corner == 2;
		const bool bottom = corner >= 2;
		const float cx = x + (right ? width - radius : radius);
		const float cy = y + (bottom ? height - radius : radius);
		const float start = corner == 0 ? pi : corner == 1 ? 1.5f * pi : corner == 2 ? 0.0f : 0.5f * pi;
		glBegin(GL_TRIANGLE_FAN);
		glVertex2f(x + (right ? width : 0), y + (bottom ? height : 0));
		for (int segment = 0; segment <= 5; ++segment) {
			const float angle = start + 0.5f * pi * segment / 5;
			glVertex2f(cx + radius * std::cos(angle), cy + radius * std::sin(angle));
		}
		glEnd();
	}
}
}

GitWidget::GitWidget(Widget* parent) : Widget(parent) {
	id = MST::toMonoString("Git");
	auto addButton = [this](const char* label, Button::OnClick click) {
		const int index = (int)buttons.size();
		auto b = new Button(this, MST::toMonoString(label),
			[this, index](Button* b, int, int, int, int, int w, int h) {
				const int gap = App::text_padding;
				int x = t_x + gap, y = t_y + gap;
				for (int i = 0; i < index; ++i) {
					x = buttons[i]->t_x + buttons[i]->t_w + gap;
					y = buttons[i]->t_y;
				}
				if (x + w > t_x + t_w - gap && index) { x = t_x + gap; y += h + gap; }
				b->t_x = x; b->t_y = y;
			}, click);
		buttons.push_back(b);
	};
	addButton("Refresh", [this](Button*) { refresh(); });
	addButton("Changes", [this](Button*) { history = false; rebuild(false); });
	addButton("History", [this](Button*) { history = true; rebuild(false); });
	addButton("Collapse", [this](Button*) {
		for (const auto& key : rowKeys) if (!key.empty()) collapsed.insert(key);
		rebuild();
	});
	addButton("Expand", [this](Button*) { collapsed.clear(); rebuild(); });
	addButton("Commit & Push", [this](Button*) {
		if (!remote && !data.status.empty()) App::gitPush();
	});
	view = new TextEdit(this, [this](Widget* w) {
		const auto b = buttons.back();
		w->t_x = t_x;
		w->t_y = b->t_y + b->t_h + App::text_padding;
		const int lane = std::max(1, (int)(TextRenderer::get_text_width(1) * 1.15));
		w->t_w = std::max(0, t_w - lane);
		w->t_h = std::max(0, t_y + t_h - w->t_y - lane);
	});
	view->allow_edits = false;
	view->alreadyHighlighted = true;
	view->highlighter = nullptr;
	view->scrollbar_vertical = view->scrollbar_horizontal = false;
	view->context_menu_enabled = true;
	view->draw_border = false;
	view->surface = TextEdit::Surface::Control;
	// Separate tracks reserve space outside the TextEdit. Reuse its scroll
	// callbacks, but let the Git panel own layout, rendering, and hit testing.
	verticalTrack = new Widget(this);
	horizontalTrack = new Widget(this);
	verticalScroll = new Scrollbar(verticalTrack);
	horizontalScroll = new Scrollbar(horizontalTrack);
	horizontalScroll->horizontal = true;
	verticalScroll->getScrollInfo = view->scrollbar_v->getScrollInfo;
	verticalScroll->scrollTo = view->scrollbar_v->scrollTo;
	horizontalScroll->getScrollInfo = view->scrollbar_h->getScrollInfo;
	horizontalScroll->scrollTo = view->scrollbar_h->scrollTo;
	rebuild(false);
}

void GitWidget::refresh() {
	if (pending || remote) return;
	lastRefresh = std::chrono::steady_clock::now();
	pending = std::make_shared<Snapshot>();
	pending->folder = folder;
	// The worker owns only its snapshot, so closing the panel never blocks or
	// leaves a callback referring to a deleted widget.
	std::thread([result = pending]() {
		try {
			auto root = runGit(result->folder, {"rev-parse", "--show-toplevel"});
			if (!root.ok) {
				result->error = root.text;
				result->ready.store(true);
				App::rerender = true;
				return;
			}
			if (!root.text.empty() && root.text.back() == '\n') root.text.pop_back();
			if (!root.text.empty() && root.text.back() == '\r') root.text.pop_back();
			auto status = runGit(root.text, {"status", "--porcelain=v1", "-b", "-z", "--untracked-files=all"});
			if (!status.ok) result->error = status.text;
			else {
				result->status = std::move(status.text);
				// Porcelain -z paths are relative to the repository root, including
				// when the selected folder is a subdirectory. Read previews without
				// staging files or following symlinks to their targets.
				std::istringstream entries(result->status);
				std::string entry;
				std::size_t budget = 2 * 1024 * 1024;
				while (std::getline(entries, entry, '\0')) {
					if (entry.compare(0, 3, "?? ") == 0) {
						NewFile file;
						file.path = entry.substr(3);
						if (result->newFiles.size() >= 200 || budget == 0) {
							file.note = "Preview omitted: total preview limit reached.";
						} else {
							const auto path = std::filesystem::u8path(root.text) / std::filesystem::u8path(file.path);
							std::error_code error;
							auto info = std::filesystem::symlink_status(path, error);
							if (!error && std::filesystem::is_symlink(info)) {
								file.text = std::filesystem::read_symlink(path, error).generic_u8string();
								file.note = error ? "Unable to read symbolic link." : "Symbolic link (link target shown below).";
							} else if (!error && std::filesystem::is_regular_file(info)) {
								std::ifstream input(path, std::ios::binary);
								const auto limit = std::min<std::size_t>(128 * 1024, budget);
								std::string bytes(limit + 1, '\0');
								input.read(bytes.data(), (std::streamsize)bytes.size());
								bytes.resize((std::size_t)input.gcount());
								if (!input.is_open() || input.bad()) file.note = "Unable to read file.";
								else if (bytes.find('\0', 0) < std::min<std::size_t>(bytes.size(), 8000)) file.note = "Binary file (new).";
								else {
									if (bytes.size() > limit) { bytes.resize(limit); file.note = "Preview truncated (file or total preview size limit)."; }
									budget -= bytes.size();
									file.text = std::move(bytes);
								}
							} else file.note = "Preview unavailable for this path.";
						}
						result->newFiles.push_back(std::move(file));
					} else if (entry.size() >= 3 && (entry[0] == 'R' || entry[0] == 'C' || entry[1] == 'R' || entry[1] == 'C')) {
						std::getline(entries, entry, '\0'); // old path in a rename/copy record
					}
				}
				auto diff = runGit(root.text, {"diff", "--no-ext-diff", "--no-textconv", "--no-color", "--unified=3", "--submodule=short"});
				if (diff.ok) result->unstaged = std::move(diff.text); else result->error += diff.text;
				diff = runGit(root.text, {"diff", "--cached", "--no-ext-diff", "--no-textconv", "--no-color", "--unified=3", "--submodule=short"});
				if (diff.ok) result->staged = std::move(diff.text); else result->error += diff.text;
				auto log = runGit(root.text, {"log", "-20", "--no-color", "--date=short", "--format=%h  %ad  %s (%an)", "--decorate=short"});
				result->log = log.ok ? std::move(log.text) : "No commit history available.\n";
			}
		} catch (const std::exception& e) { result->error = e.what(); }
		result->ready.store(true);
		App::rerender = true;
	}).detach();
	App::rerender = true;
}

void GitWidget::position(int x, int y, int width, int height) {
	const std::string current = App::settings->getValue("current_folder", getExecutableDir());
	const bool isRemote = FileBackends::isRemote();
	if (current != folder || remote != isRemote) {
		folder = current; remote = isRemote;
		pending.reset(); collapsed.clear();
		data.status.clear(); data.unstaged.clear(); data.staged.clear(); data.log.clear(); data.error.clear();
		data.newFiles.clear();
		rebuild(false);
		refresh();
	}
	if (pending && pending->ready.load()) {
		const bool changed = data.status != pending->status || data.unstaged != pending->unstaged ||
			data.staged != pending->staged || data.log != pending->log || data.error != pending->error || data.newFiles != pending->newFiles;
		data.status = std::move(pending->status);
		data.unstaged = std::move(pending->unstaged);
		data.staged = std::move(pending->staged);
		data.log = std::move(pending->log);
		data.error = std::move(pending->error);
		data.newFiles = std::move(pending->newFiles);
		pending.reset();
		if (changed) rebuild();
	}
	if (!remote && !pending && std::chrono::steady_clock::now() - lastRefresh > std::chrono::seconds(5)) refresh();
	t_x = x; t_y = y; t_w = std::max(0, width); t_h = std::max(0, height);
	for (auto b : buttons) b->position(x, y, t_w, t_h);
	view->position(x, y, t_w, t_h);
	const int lane = std::max(1, (int)(TextRenderer::get_text_width(1) * 1.15));
	verticalTrack->position(view->t_x + view->t_w, view->t_y, lane, view->t_h);
	horizontalTrack->position(view->t_x, view->t_y + view->t_h, view->t_w, lane);
	if (is_visible && cursor_in_this && headerRowAt(App::mouseX, App::mouseY) >= 0)
		App::expectedCursorType = 3;
}

void GitWidget::rebuild(bool preserveScroll) {
	if (!view) return;
	view->draw_border = history;
	std::vector<MST::MonoString> lines;
	std::vector<int> roles;
	rowKeys.clear();
	regions.clear();
	gapRows.clear();
	std::vector<int> openRegions;
	auto row = [&](const std::string& text, int role = 0, const std::string& key = "") {
		lines.push_back(MST::toMonoString(text)); roles.push_back(role); rowKeys.push_back(key);
	};
	auto gap = [&]() {
		// A real blank row keeps scrolling, selection, and hit testing aligned.
		// A blank content row can still be inside the preceding region. Only
		// reuse a row that was explicitly added as an outside separator.
		if (!gapRows.empty() && gapRows.back() == (int)lines.size() - 1) return;
		gapRows.push_back((int)lines.size());
		row("");
	};
	auto closeRegions = [&](int depth) {
		while (!openRegions.empty() && regions[openRegions.back()].depth >= depth) {
			regions[openRegions.back()].end = (int)lines.size();
			openRegions.pop_back();
		}
	};
	auto heading = [&](const std::string& text, const std::string& key, int depth) {
		closeRegions(depth);
		gap();
		bool closed = collapsed.count(key) != 0;
		std::string label = std::string(closed ? "[+] " : "[-] ") + text;
		int parent = openRegions.empty() ? -1 : openRegions.back();
		regions.push_back({(int)lines.size(), (int)lines.size() + 1, depth, parent, MST::toMonoString(label)});
		openRegions.push_back((int)regions.size() - 1);
		row(std::string(depth * 2, ' ') + label, -3, key);
		return closed;
	};
	const bool showStatus = history || !heading("Repository status", "status", 0);
	if (showStatus) {
		row("Git  |  " + displayPath(folder));
		if (remote) row("Git panel is currently available for local folders only.");
		else if (data.status.empty() && data.error.empty()) row("Loading repository...");
		else {
			std::istringstream status(data.status);
			std::string entry;
			int changed = 0;
			while (std::getline(status, entry, '\0')) {
				if (entry.compare(0, 3, "## ") == 0) { row("Branch: " + displayPath(entry.substr(3))); continue; }
				if (entry.size() < 3) continue;
				if (!history && entry.compare(0, 3, "?? ") != 0) row("  " + displayPath(entry));
				++changed;
				if (entry[0] == 'R' || entry[0] == 'C' || entry[1] == 'R' || entry[1] == 'C') {
					std::string original;
					std::getline(status, original, '\0');
					if (!history) row("     from " + displayPath(original));
				}
			}
			if (!data.status.empty()) row(changed ? std::to_string(changed) + " changed path(s)  |  X = index, Y = worktree; ?? = untracked" : "Working tree clean.");
			row("");
			if (!data.error.empty()) {
				std::istringstream errors(data.error);
				while (std::getline(errors, entry)) row(entry, -2);
			}
		}
	}
	closeRegions(0);
	if (!remote && !data.status.empty()) {
		std::string entry;
		if (history) {
			row("Recent commits", -3);
			std::istringstream log(data.log);
			while (std::getline(log, entry)) row(entry);
		} else {
			auto diff = [&](const std::string& text, const std::string& name) {
				if (heading(name, name, 0)) return;
				if (text.empty()) { row("  No changes."); return; }
				std::istringstream stream(text);
				std::string line, fileKey;
				bool fileClosed = false, hunkClosed = false;
				int hunk = 0;
				while (std::getline(stream, line)) {
					std::size_t prefix = line.compare(0, 11, "diff --git ") == 0 ? 11 :
						line.compare(0, 10, "diff --cc ") == 0 ? 10 :
						line.compare(0, 16, "diff --combined ") == 0 ? 16 : 0;
					if (prefix) {
						fileKey = name + ":" + line;
						fileClosed = heading(line.substr(prefix), fileKey, 1);
						hunkClosed = false; hunk = 0;
					} else if (!fileClosed && line.compare(0, 2, "@@") == 0) {
						hunkClosed = heading(line, fileKey + ":" + std::to_string(++hunk), 2);
					} else if (!fileClosed && !hunkClosed) {
						int role = !line.empty() && line[0] == '+' ? -1 : !line.empty() && line[0] == '-' ? -2 : 0;
						row(std::string(hunk ? 6 : 4, ' ') + line, role);
					}
				}
			};
			diff(data.unstaged, "Unstaged changes");
			diff(data.staged, "Staged changes");
			if (!heading("Untracked files (" + std::to_string(data.newFiles.size()) + ")", "untracked", 0)) {
				if (data.newFiles.empty()) row("  No untracked files.");
				for (const auto& file : data.newFiles) {
					const std::string key = "untracked:" + file.path;
					if (heading(displayPath(file.path) + " (new file)", key, 1)) continue;
					if (!file.note.empty()) row("    " + file.note);
					if (file.text.empty()) {
						if (file.note.empty()) row("    Empty file.");
						continue;
					}
					const auto count = std::count(file.text.begin(), file.text.end(), '\n') + (file.text.back() != '\n' ? 1 : 0);
					if (heading("@@ -0,0 +1," + std::to_string(count) + " @@ (new file)", key + ":content", 2)) continue;
					std::istringstream content(file.text);
					std::string line;
					while (std::getline(content, line)) {
						if (!line.empty() && line.back() == '\r') line.pop_back();
						row("      +" + line, -1);
					}
				}
			}
		}
	}
	closeRegions(0);
	double vertical = preserveScroll ? view->scrolled_to_vert : 0;
	double horizontal = preserveScroll ? view->scrolled_to_horz : 0;
	view->setFullLines(lines);
	for (std::size_t i = 0; i < view->lines.size() && i < roles.size(); ++i) {
		auto& line = view->lines[i];
		if (roles[i]) {
			CW_HighlightToken token{};
			token.start_byte = 0; token.end_byte = line.line_text.length + 1; token.role = roles[i];
			line.tokens = {token};
		}
		line.visual_length = view->getVisLen(line.line_text);
		line.changed = false; line.highlightinguptodate = true;
	}
	view->scrolled_to_vert = std::min(vertical, (double)std::max(0, (int)lines.size() - 1));
	view->scrolled_to_horz = horizontal;
	view->DO_POSITION = true;
	App::rerender = true;
}

void GitWidget::render() {
	if (!is_visible) return;
	App::runWithRoundedClip(t_x, t_y, t_w, t_h, App::themeCornerRadius(t_w, t_h), [this]() {
		App::DrawRect(t_x, t_y, t_w, t_h, App::theme.main_background_color);
		for (auto b : buttons) {
			App::runWithSKIZ(b->t_x, b->t_y, b->t_w, b->t_h, [&]() { b->render(); });
		}
		App::runWithSKIZ(view->t_x, view->t_y, view->t_w, view->t_h, [&]() {
			view->render();
			App::runWithRoundedClip(view->t_x, view->t_y, view->t_w, view->t_h,
				App::themeCornerRadius(view->t_w, view->t_h), [&]() { renderRegions(); });
		});
		verticalTrack->render();
		horizontalTrack->render();
	});
}

void GitWidget::renderRegions() {
	if (regions.empty() || view->t_w <= 0 || view->t_h <= 0) return;
	const int lineHeight = TextRenderer::get_text_height();
	const int charWidth = TextRenderer::get_text_width(1);
	const int pad = App::text_padding;
	const int left = view->t_x;
	const int right = left + view->t_w;
	const int top = view->t_y;
	const int bottom = view->t_y + view->t_h;
	if (right <= left || bottom <= top || lineHeight <= 0 || charWidth <= 0) return;
	const double origin = top + pad - view->scrolled_to_vert * lineHeight;
	auto rowY = [&](int row) { return (int)std::floor(origin + (double)row * lineHeight); };
	const int first = std::max(0, (int)std::floor(view->scrolled_to_vert - (double)pad / lineHeight));
	const int last = first + (bottom - top) / lineHeight + 3;

	// Find the region containing the viewport start, including its ancestors,
	// then visit only headers that enter the viewport below it.
	auto next = std::upper_bound(regions.begin(), regions.end(), first,
		[](int row, const Region& r) { return row < r.first; });
	std::vector<int> visible;
	int index = (int)(next - regions.begin()) - 1;
	while (index >= 0) {
		if (regions[index].end > first) visible.push_back(index);
		index = regions[index].parent;
	}
	std::reverse(visible.begin(), visible.end());
	for (; next != regions.end() && next->first < last; ++next)
		visible.push_back((int)(next - regions.begin()));
	const int hoveredHeader = headerRowAt(App::mouseX, App::mouseY);

	App::runWithSKIZ(left, top, right - left, bottom - top, [&]() {
		// The TextEdit fills its entire viewport, including padding before the
		// first row and empty space after the document. Those areas are gutters.
		const int contentTop = std::clamp(rowY(0), top, bottom);
		const int contentBottom = std::clamp(rowY((int)view->lines.size()), top, bottom);
		if (contentTop > top)
			App::DrawRect(left, top, right - left, contentTop - top, App::theme.main_background_color);
		if (contentBottom < bottom)
			App::DrawRect(left, contentBottom, right - left, bottom - contentBottom, App::theme.main_background_color);
		// Hide scrolled body/header text in the card gutters before drawing
		// any outlines. Doing this in a separate pass preserves parent borders.
		for (int i : visible) {
			const auto& r = regions[i];
			const int x = left + std::max(2, pad / 2) + r.depth * charWidth * 2;
			const int edge = right - std::max(2, pad / 2);
			const int y = rowY(r.first);
			const int clippedTop = std::max(top, y), clippedBottom = std::min(bottom, rowY(r.end));
			if (clippedBottom > clippedTop) {
				App::DrawRect(left, clippedTop, std::min(right, x) - left, clippedBottom - clippedTop, App::theme.main_background_color);
				App::DrawRect(edge, clippedTop, right - edge, clippedBottom - clippedTop, App::theme.main_background_color);
			}
			if (y < bottom && y + lineHeight > top)
				App::DrawRect(left, y, right - left, lineHeight, App::theme.main_background_color);
		}
		for (auto it = std::lower_bound(gapRows.begin(), gapRows.end(), first);
			it != gapRows.end() && *it < last; ++it) {
			App::DrawRect(left, rowY(*it), right - left, lineHeight, App::theme.main_background_color);
		}
		for (int i : visible) {
			const auto& r = regions[i];
			const int x = left + std::max(2, pad / 2) + r.depth * charWidth * 2;
			const int width = right - x - std::max(2, pad / 2);
			if (width <= pad) continue;
			const int y = rowY(r.first), end = rowY(r.end);
			const int height = end - y;
			const float radius = App::themeCornerRadius(width, height);
			clearRegionCorners(x, y, width, height, radius, App::theme.main_background_color);
			if (y < bottom && y + lineHeight > top) {
				const bool hovered = cursor_in_this && hoveredHeader == r.first;
				Color* background = r.depth == 0 ? App::theme.hover_background_color :
					r.depth == 1 ? App::theme.extras_background_color : App::theme.overlay_background_color;
				App::runWithRoundedClip(x, y, width, height, radius, [&]() {
					App::DrawRect(x, y, width, lineHeight, hovered ? App::theme.hover_background_color : background);
					// Header text stays fixed horizontally while the diff body scrolls.
					const int textX = x + pad;
					const int count = std::max(0, (width - pad * 2) / charWidth);
					std::vector<Color*> colors(std::min((int)r.label.length, count), App::theme.main_text_color);
					App::runWithSKIZ(textX, y + 1, std::max(0, width - pad * 2), lineHeight - 2, [&]() {
						TextRenderer::draw_text_substring(textX, y, r.label, 0, colors.size(), colors, false);
					});
				});
			}
		}
		// Draw every outline and header separator after all backgrounds and
		// corner masks, so nested cards cannot erase their parent's border.
		Color* border = App::activeLeafNode == view ? view->activeBorderColor : view->borderColor;
		if (!border) return;
		for (int i : visible) {
			const auto& r = regions[i];
			const int x = left + std::max(2, pad / 2) + r.depth * charWidth * 2;
			const int width = right - x - std::max(2, pad / 2);
			if (width <= pad) continue;
			const int y = rowY(r.first), height = rowY(r.end) - y;
			const float radius = App::themeCornerRadius(width, height);
			if (height > lineHeight && y < bottom && y + lineHeight > top) {
				App::runWithRoundedClip(x, y, width, height, radius, [&]() {
					App::DrawRect(x, y + lineHeight - App::border_width, width, App::border_width, border);
				});
			}
			if (radius > 0.0f) App::DrawRoundBorder(x, y, width, height, border, 5, radius);
			else App::DrawBorder(x, y, width, height, border);
		}
	});
}

int GitWidget::headerRowAt(int x, int y) const {
	if (!view || x < view->t_x || x >= view->t_x + view->t_w ||
		y < view->t_y || y >= view->t_y + view->t_h) return -1;
	const int lineHeight = TextRenderer::get_text_height();
	const int charWidth = TextRenderer::get_text_width(1);
	if (lineHeight <= 0 || charWidth <= 0) return -1;
	const int row = (int)std::floor(view->scrolled_to_vert +
		(double)(y - view->t_y - App::text_padding) / lineHeight);
	if (row < 0 || row >= (int)rowKeys.size() || rowKeys[row].empty()) return -1;
	auto region = std::lower_bound(regions.begin(), regions.end(), row,
		[](const Region& r, int line) { return r.first < line; });
	if (region == regions.end() || region->first != row) return -1;
	const int inset = std::max(2, App::text_padding / 2);
	const int left = view->t_x + inset + region->depth * charWidth * 2;
	const int right = view->t_x + view->t_w - inset;
	return right - left > App::text_padding && x >= left && x < right ? row : -1;
}

bool GitWidget::on_mouse_button_event(int button, int action, int mods) {
	if (!is_visible) return false;
	if (verticalScroll->on_mouse_button_event(button, action, mods) ||
		horizontalScroll->on_mouse_button_event(button, action, mods)) {
		App::setActiveLeafNode(view);
		return true;
	}
	if (!cursor_in_this) return false;
	for (auto b : buttons) if (b->on_mouse_button_event(button, action, mods)) return true;
	if (view->cursor_in_this && button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
		const int row = headerRowAt(App::mouseX, App::mouseY);
		if (row >= 0) {
			const std::string key = rowKeys[row];
			if (!collapsed.erase(key)) collapsed.insert(key);
			rebuild();
			App::setActiveLeafNode(view);
			return true;
		}
	}
	return view->on_mouse_button_event(button, action, mods);
}
