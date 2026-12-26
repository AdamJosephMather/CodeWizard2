#include "widgetchooser.h"
#include "button.h"
#include "chat.h"
#include "compare.h"
#include "editor.h"
#include "filetree.h"
#include "globe.h"
#include "lspdebug.h"
#include "settings.h"
#include "mathwindow.h"
#include "gitwidget.h"
#include "asteroids.h"
#include "graphwindow.h"
#include "text_renderer.h"
#include "application.h"
#include "terminalwidgettabbed.h"
#include "statusbar.h"
#include "typingtest.h"

WidgetChooser::WidgetChooser(Widget* parent) : Widget(parent) {
	id = MST::toMonoString("Widgetchooser");
	
	auto text = MST::toMonoString("Editor View");
	b1 = new Button(this, text, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = t_y+App::text_padding*2+TextRenderer::get_text_height();
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		std::cout << "Init editor in relacement\n";
		App::ReplaceWith(this, new Editor(nullptr));
		App::deleteWidget(this);
	});
	
	auto text2 = MST::toMonoString("File Tree");
	b2 = new Button(this, text2, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b1->t_y+b1->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new FileTree(nullptr));
		std::cout << "Creating file tree\n";
		App::deleteWidget(this);
	});
	
	auto text3 = MST::toMonoString("Settings Menu");
	b3 = new Button(this, text3, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b2->t_y+b2->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new Settings(nullptr));
		std::cout << "Creating settings menu\n";
		App::deleteWidget(this);
	});
	
	auto text4 = MST::toMonoString("Compare Two Files");
	b4 = new Button(this, text4, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b3->t_y+b3->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new Compare(nullptr, [&](Widget* w){
			return;
		}));
		std::cout << "Creating compare menu\n";
		App::deleteWidget(this);
	});
	
	auto text5 = MST::toMonoString("AI Chat");
	b5 = new Button(this, text5, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b4->t_y+b4->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new Chat(nullptr));
		std::cout << "Creating chat menu\n";
		App::deleteWidget(this);
	});
	
	auto text6 = MST::toMonoString("LSP Debugger");
	b6 = new Button(this, text6, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b5->t_y+b5->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new LspDebug(nullptr));
		std::cout << "Creating lsp debug menu\n";
		App::deleteWidget(this);
	});
	
	auto text7 = MST::toMonoString("Terminal");
	b7 = new Button(this, text7, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b6->t_y+b6->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new TerminalWidgetTabbed(nullptr));
		std::cout << "Creating terminal\n";
		App::deleteWidget(this);
	});
	
	auto text8 = MST::toMonoString("Math Window");
	b8 = new Button(this, text8, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b7->t_y+b7->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new MathWindow(nullptr));
		std::cout << "Creating mathwindow\n";
		App::deleteWidget(this);
	});
	
	auto gitButton = new Button(this, MST::toMonoString("Git"), [this](Button* button, int, int, int, int, int tw, int th) {
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b8->t_y+b8->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [this](Button*) {
		App::ReplaceWith(this, new GitWidget(nullptr));
		App::deleteWidget(this);
	});

	auto text9 = MST::toMonoString("Asteroids");
	b9 = new Button(this, text9, [this, gitButton](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = gitButton->t_y+gitButton->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new Asteroids(nullptr));
		std::cout << "Creating asteroids\n";
		App::deleteWidget(this);
	});
	
	auto text10 = MST::toMonoString("Graph Window");
	b10 = new Button(this, text10, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b9->t_y+b9->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new GraphWindow(nullptr));
		std::cout << "Creating graphwindow\n";
		App::deleteWidget(this);
	});
	
	auto text11 = MST::toMonoString("Status Bar");
	b11 = new Button(this, text11, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b10->t_y+b10->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new StatusBar(nullptr));
		std::cout << "Creating statusbar\n";
		App::deleteWidget(this);
	});
	
	auto text12 = MST::toMonoString("Typing Test");
	b12 = new Button(this, text12, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b11->t_y+b11->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new TypingTest(nullptr));
		std::cout << "Creating typing test\n";
		App::deleteWidget(this);
	});
	
	auto text13 = MST::toMonoString("Globe");
	b13 = new Button(this, text13, [&](Button* button, int x, int y, int w, int h, int tw, int th){
		button->t_x = t_x+t_w/2-tw/2;
		button->t_y = b12->t_y+b12->t_h+App::text_padding/2;
		button->t_h = th-App::text_padding;
	}, [&](Button* button) {
		App::ReplaceWith(this, new Globe(nullptr));
		std::cout << "Creating globe\n";
		App::deleteWidget(this);
	});
}

void WidgetChooser::render() {
	if (!is_visible) return;
	const float radius = App::themeCornerRadius(t_w, t_h);
	App::runWithRoundedClip(t_x, t_y, t_w, t_h, radius, [&]() {
		App::DrawRect(t_x, t_y, t_w, t_h, App::theme.extras_background_color);

		auto txt = MST::toMonoString("Widget Chooser");
		TextRenderer::draw_text(t_x+t_w/2-TextRenderer::get_text_width(txt.length)/2, t_y+App::text_padding, txt, App::theme.main_text_color);

		Widget::render();

		if (radius > 0.0f) {
			App::DrawRoundBorder(t_x, t_y, t_w, t_h, App::theme.border, 5, radius);
		}else{
			App::DrawBorder(t_x, t_y, t_w, t_h, App::theme.border);
		}
	});
}
