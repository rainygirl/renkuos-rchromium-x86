// imeprobe: plays an input method against R Chromium's content view, the
// way a Korean input method does when it shows the Hanja candidate list:
// STARTED (with our messenger as be:reply_to), CHANGED "언어" (unconfirmed),
// LOCATION_REQUEST, and prints each location reply. Then it moves the
// window by (+40,+30), asks again, moves it back, confirms "言語" and stops.
//
//   imeprobe <team>
//
// <team> is the R Chromium browser process. Output, one item per line:
//
//   window frame L,T - R,B
//   location_reply X,Y height H (+S.SSSs)
//   replies: N
//   moved window frame L,T - R,B
//   location_reply X,Y height H (+S.SSSs)
//   replies after move: N
//
// renkuos-rchromium-arm64's smoke/run.sh --ime and renkuos-rchromium-x86's
// scripts/check-on-device.sh parse these lines. C++98 so that gcc2 on x86_gcc2 builds it.
#include <Application.h>
#include <Input.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>
#include <stdio.h>
#include <stdlib.h>

static team_id sTeam;
static bigtime_t sStart;
static int32 sReplies = 0;

// The content view, a child of the window: "ChromiumView" in the 154 port
// (arm64, x86_64), "Chromium canvas" in the 114 port (x86_gcc2).
static BMessenger FindContentView(BMessenger& app)
{
	static const char* const kNames[] = { "ChromiumView", "Chromium canvas" };
	for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
		BMessage get(B_GET_PROPERTY), reply;
		get.AddSpecifier("Messenger");
		get.AddSpecifier("View", kNames[i]);
		get.AddSpecifier("Window", (int32)0);
		BMessenger result;
		if (app.SendMessage(&get, &reply, 5000000, 5000000) == B_OK
			&& reply.FindMessenger("result", &result) == B_OK
			&& result.IsValid()) {
			printf("content view \"%s\"\n", kNames[i]);
			return result;
		}
	}
	printf("could not find the content view\n");
	return BMessenger();
}

static bool Frame(BMessenger& app, BRect* frame)
{
	BMessage get(B_GET_PROPERTY), reply;
	get.AddSpecifier("Frame");
	get.AddSpecifier("Window", (int32)0);
	return app.SendMessage(&get, &reply, 5000000, 5000000) == B_OK
		&& reply.FindRect("result", frame) == B_OK;
}

static void PrintFrame(const char* what, BRect r)
{
	printf("%s %.0f,%.0f - %.0f,%.0f\n", what, r.left, r.top, r.right, r.bottom);
	fflush(stdout);
}

static bool SetFrame(BMessenger& app, BRect frame)
{
	BMessage set(B_SET_PROPERTY), reply;
	set.AddSpecifier("Frame");
	set.AddSpecifier("Window", (int32)0);
	set.AddRect("data", frame);
	return app.SendMessage(&set, &reply, 5000000, 5000000) == B_OK;
}

static void Ime(BMessenger& view, int32 op, const char* text, bool confirmed)
{
	BMessage m(B_INPUT_METHOD_EVENT);
	m.AddInt32("be:opcode", op);
	if (op == B_INPUT_METHOD_STARTED)
		m.AddMessenger("be:reply_to", BMessenger(be_app));
	if (text != NULL) {
		m.AddString("be:string", text);
		m.AddBool("be:confirmed", confirmed);
	}
	view.SendMessage(&m);
}

static int32 Worker(void*)
{
	BMessenger app(NULL, sTeam);
	BRect frame;
	if (!Frame(app, &frame)) {
		printf("could not get the window frame\n");
		be_app->PostMessage(B_QUIT_REQUESTED);
		return 0;
	}
	PrintFrame("window frame", frame);
	BMessenger view = FindContentView(app);
	if (view.IsValid()) {
		sStart = system_time();
		Ime(view, B_INPUT_METHOD_STARTED, NULL, false);
		Ime(view, B_INPUT_METHOD_CHANGED, "\xec\x96\xb8\xec\x96\xb4", false);
		Ime(view, B_INPUT_METHOD_LOCATION_REQUEST, NULL, false);
		snooze(1500000);
		int32 first = sReplies;
		printf("replies: %d\n", (int)first);
		fflush(stdout);

		BRect moved = frame;
		moved.OffsetBy(40, 30);
		if (SetFrame(app, moved)) {
			snooze(500000);
			BRect now;
			if (Frame(app, &now))
				PrintFrame("moved window frame", now);
			Ime(view, B_INPUT_METHOD_LOCATION_REQUEST, NULL, false);
			snooze(1500000);
			printf("replies after move: %d\n", (int)(sReplies - first));
			fflush(stdout);
			SetFrame(app, frame);
		} else
			printf("could not move the window\n");

		Ime(view, B_INPUT_METHOD_CHANGED, "\xe8\xa8\x80\xe8\xaa\x9e", true);
		Ime(view, B_INPUT_METHOD_STOPPED, NULL, false);
		snooze(200000);
	}
	be_app->PostMessage(B_QUIT_REQUESTED);
	return 0;
}

class Probe : public BApplication {
public:
	Probe() : BApplication("application/x-vnd.rch-imeprobe") {}
	void ReadyToRun() {
		resume_thread(spawn_thread(Worker, "worker", B_NORMAL_PRIORITY, NULL));
	}
	void MessageReceived(BMessage* m) {
		int32 op;
		if (m->what == B_INPUT_METHOD_EVENT
			&& m->FindInt32("be:opcode", &op) == B_OK
			&& op == B_INPUT_METHOD_LOCATION_REQUEST) {
			BPoint p;
			float h = -1;
			m->FindPoint("be:location_reply", 0, &p);
			m->FindFloat("be:height_reply", &h);
			printf("location_reply %.0f,%.0f height %.0f (+%.3fs)\n", p.x, p.y,
				h, (system_time() - sStart) / 1e6);
			fflush(stdout);
			sReplies++;
			return;
		}
		BApplication::MessageReceived(m);
	}
};

int main(int argc, char** argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: imeprobe <team>\n");
		return 2;
	}
	sTeam = atoi(argv[1]);
	Probe probe;
	probe.Run();
	return 0;
}
