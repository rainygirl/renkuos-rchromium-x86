/*
 * Copyright 2026 rainygirl. Distributed under the terms of the MIT License.
 *
 * "Open in R Chromium": the preferred application of text/html once R
 * Chromium is the default browser (packaging/default-browser.sh). Installed
 * as apps/RChromium/Open in R Chromium, next to the launcher.
 *
 * Haiku hands an application the documents it is to open as a
 * B_REFS_RECEIVED message, not on its command line: Tracker's double-click,
 * "Open with" and /bin/open <file> all do. R Chromium's launcher is a shell
 * script, which has nowhere to receive that message, so a document sent to
 * it was lost and the browser came up with its start page. This small
 * application takes the files (and addresses, B_ARGV_RECEIVED) and starts
 * the launcher with their paths, which opens them in a running R Chromium or
 * starts one with them; then it quits.
 *
 * Built with Haiku's gcc for each architecture (packaging/opener/build.sh).
 */

#include <Application.h>
#include <Entry.h>
#include <Message.h>
#include <OS.h>
#include <Path.h>
#include <image.h>

#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

static const char* kSignature = "application/x-vnd.rainygirl-RChromium-open";

class Opener : public BApplication {
public:
	Opener() : BApplication(kSignature) {}

	void ArgvReceived(int32 argc, char** argv)
	{
		const char* cwd = NULL;
		BMessage* message = CurrentMessage();
		if (message == NULL || message->FindString("cwd", &cwd) != B_OK)
			cwd = NULL;
		for (int32 i = 1; i < argc; i++) {
			if (argv[i] == NULL || argv[i][0] == '\0')
				continue;
			std::string item(argv[i]);
			// a file named relative to the caller's folder
			if (item[0] != '/' && item[0] != '-'
				&& item.find(':') == std::string::npos && cwd != NULL) {
				BPath path(cwd, argv[i]);
				if (path.InitCheck() == B_OK && BEntry(path.Path()).Exists())
					item = path.Path();
			}
			fItems.push_back(item);
		}
	}

	void RefsReceived(BMessage* message)
	{
		entry_ref ref;
		for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++) {
			BPath path(&ref);
			if (path.InitCheck() == B_OK)
				fItems.push_back(path.Path());
		}
	}

	void ReadyToRun()
	{
		_RunLauncher();
		Quit();
	}

private:
	// The launcher next to this file: rchromium.sh in rchromium_x86 (whose
	// "R Chromium" is the browser itself), "R Chromium" in the 64-bit
	// packages.
	bool _FindLauncher(BPath& launcher)
	{
		image_info info;
		int32 cookie = 0;
		while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
			if (info.type != B_APP_IMAGE)
				continue;
			BPath dir;
			if (BPath(info.name).GetParent(&dir) != B_OK)
				return false;
			static const char* const kNames[] = { "rchromium.sh", "R Chromium" };
			for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
				BPath candidate(dir.Path(), kNames[i]);
				if (candidate.InitCheck() == B_OK
					&& BEntry(candidate.Path()).Exists()) {
					launcher = candidate;
					return true;
				}
			}
			return false;
		}
		return false;
	}

	void _RunLauncher()
	{
		BPath launcher;
		if (!_FindLauncher(launcher))
			return;
		// "--" never: the launcher treats every argument that does not start
		// with "-" as an address or a file, and these never do.
		std::vector<const char*> args;
		args.push_back("/bin/sh");
		args.push_back(launcher.Path());
		for (size_t i = 0; i < fItems.size(); i++) {
			if (fItems[i][0] != '-')
				args.push_back(fItems[i].c_str());
		}
		args.push_back(NULL);
		thread_id team = load_image(args.size() - 1, &args[0],
			const_cast<const char**>(environ));
		if (team >= 0)
			resume_thread(team);
	}

	std::vector<std::string> fItems;
};


int
main()
{
	Opener app;
	app.Run();
	return 0;
}
