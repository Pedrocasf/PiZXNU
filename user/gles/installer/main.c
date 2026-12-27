/*
 * PiZXNU: an app for iOS 4.2.1 that installs another, the one in the folder
 * "payload" of its own bundle, where iOS keeps those from the App Store:
 * /var/mobile/Applications/<a UUID>/<some.app>. It copies the files as the
 * user that all apps run as, then puts away iOS's list of apps, which iOS
 * makes again when it starts next. Run it from a ramdisk: make install-image.
 *
 * Launch Services keeps its own list, for an app's icon among other things,
 * and makes it only once. Apple's installer tells it of each app, and so does
 * this one, of all in that folder. An app without that has a white icon; to
 * mend it, run its installer again.
 *
 * It overwrites no app and none of an app's files, and refuses an app that is
 * there already. The copy gets its name only when it is complete. The files
 * "home", "name", "count" and "size" beside the payload have the app's UUID,
 * its folder's name, how many files it has and how many KB they take.
 */
#include <pzlibc.h>
#include <stdbool.h>
#include "../objc.h"

extern int	UIApplicationMain(int argc, char **argv, id class, id delegate);

/* The directory entries of iOS, which has only the kind with 64 bits. */
struct entry {
	uint32_t	number[2], offset[2];
	uint16_t	length, name_length;
	uint8_t		type;
	char		name[1024];
};
extern void		*opendir(const char *path);
extern struct entry	*readdir(void *directory);
extern int		closedir(void *directory);
extern int		fsync(int file);
/* What statfs() of iOS fills in, up to what is needed here. */
struct space {
	uint32_t	block_size;
	int32_t		io_size;
	uint64_t	blocks, unused, available;
	char		rest[4096];
};
extern int		statfs(const char *path, struct space *space);
#define ENTRY_FOLDER	4
#define ENTRY_FILE	8

#define APPS	"/var/mobile/Applications"
#define LIST	"/var/mobile/Library/Caches/com.apple.mobile.installation.plist"
/* Left free for iOS and what the apps save. */
#define SPARE	(16 * 1024)	/* KB */

struct rect {
	float	x, y, width, height;
};

static id		label;
static char		bundle[1024], status[160] = "Starting...";
static volatile int	files, kilobytes;
static volatile bool	finished;

static void
say(const char *format, ...)
{
	char line[1200];
	va_list list;
	int console = open("/dev/console", O_WRONLY);

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (console >= 0) {
		(void)write(console, line, strlen(line));
		close(console);
	}
}

static bool
failed(const char *what, const char *path)
{
	int error = errno;

	say("install: FAILED, cannot %s %s: error %d\n", what, path, error);
	snprintf(status, sizeof(status), "Cannot %s a file (error %d)", what,
	    error);
	return false;
}

static bool
copy_file(const char *from, const char *to)
{
	static char buffer[65536], again[65536];
	struct stat info;
	int in = open(from, O_RDONLY), out, n = -1;
	bool ok = true;

	if (in < 0 || fstat(in, &info) != 0)
		return failed("read", from);
	out = open(to, O_RDWR | O_CREAT | O_EXCL, info.st_mode & 0777);
	if (out < 0) {
		failed("make", to);
		close(in);
		return false;
	}
	while (ok && (n = (int)read(in, buffer, sizeof(buffer))) > 0) {
		ok = write(out, buffer, (size_t)n) == n;
		kilobytes += n / 1024;
	}
	if (!ok || n < 0 || fsync(out) != 0)
		ok = failed("write", to);
	/* Compared with what the file has now. */
	if (ok) {
		lseek(in, 0, SEEK_SET);
		lseek(out, 0, SEEK_SET);
		while (ok && (n = (int)read(in, buffer, sizeof(buffer))) > 0)
			ok = read(out, again, sizeof(again)) == n &&
			    memcmp(buffer, again, (size_t)n) == 0;
		if (!ok || n < 0)
			ok = failed("check", to);
	}
	close(in);
	if (close(out) != 0 && ok)
		ok = failed("close", to);
	files++;
	return ok;
}

static bool
copy_folder(const char *from, const char *to)
{
	void *directory = opendir(from);
	struct entry *e;
	bool ok = true;

	if (directory == NULL)
		return failed("open", from);
	if (mkdir(to, 0755) != 0) {
		closedir(directory);
		return failed("make", to);
	}
	while (ok && (e = readdir(directory)) != NULL) {
		char a[1024], b[1024];

		if (strcmp(e->name, ".") == 0 || strcmp(e->name, "..") == 0)
			continue;
		snprintf(a, sizeof(a), "%s/%s", from, e->name);
		snprintf(b, sizeof(b), "%s/%s", to, e->name);
		if (e->type == ENTRY_FOLDER)
			ok = copy_folder(a, b);
		else if (e->type == ENTRY_FILE)
			ok = copy_file(a, b);
		else
			ok = failed("understand", a);
	}
	closedir(directory);
	return ok;
}

/* The first line of a file beside the payload. */
static bool
note(const char *name, char *text, size_t size)
{
	char path[1100];
	int file, n;

	snprintf(path, sizeof(path), "%s/%s", bundle, name);
	file = open(path, O_RDONLY);
	if (file < 0)
		return failed("read", path);
	n = (int)read(file, text, size - 1);
	close(file);
	text[n > 0 ? n : 0] = 0;
	text[strcspn(text, "\n")] = 0;
	return text[0] != 0 || failed("understand", path);
}

/* Whether one of the installed apps has this folder name. */
static bool
installed(const char *app)
{
	void *directory = opendir(APPS);
	struct entry *e;
	struct stat info;
	bool found = false;

	while (directory != NULL && !found && (e = readdir(directory)) != NULL) {
		char path[1400];

		if (e->name[0] == '.')
			continue;
		snprintf(path, sizeof(path), APPS "/%s/%s", e->name, app);
		found = strstr(e->name, ".partial") == NULL &&
		    stat(path, &info) == 0;
	}
	if (directory != NULL)
		closedir(directory);
	return found;
}

/*
 * Tell Launch Services of each installed app. It does no harm to an app that
 * it knows. The number of apps, or -1.
 */
static int
register_apps(void)
{
	id workspace = PLAIN(objc_getClass("LSApplicationWorkspace"),
	    "defaultWorkspace");
	void *homes = opendir(APPS), *home;
	struct entry *e;
	int count = 0;

	if (homes == NULL || workspace == NULL) {
		say("install: FAILED, no Launch Services\n");
		if (homes != NULL)
			closedir(homes);
		return -1;
	}
	while ((e = readdir(homes)) != NULL) {
		char path[1100];

		if (e->name[0] == '.' || strstr(e->name, ".partial") != NULL)
			continue;
		snprintf(path, sizeof(path), APPS "/%s", e->name);
		home = opendir(path);
		while (home != NULL && (e = readdir(home)) != NULL) {
			size_t length = strlen(e->name);
			char app[1400];
			id url;

			if (length < 5 ||
			    strcmp(e->name + length - 4, ".app") != 0)
				continue;
			snprintf(app, sizeof(app), "%s/%s", path, e->name);
			url = ((id (*)(id, SEL, id))objc_msgSend)(
			    objc_getClass("NSURL"),
			    sel_registerName("fileURLWithPath:"),
			    CFStringCreateWithCString(NULL, app, 0x08000100));
			if (((signed char (*)(id, SEL, id))objc_msgSend)(
			    workspace, sel_registerName("registerApplication:"),
			    url)) {
				say("install: registered %s\n", e->name);
				count++;
			} else {
				say("install: FAILED to register %s\n",
				    e->name);
			}
		}
		if (home != NULL)
			closedir(home);
	}
	closedir(homes);
	return count;
}

static void *
install(void *unused)
{
	static const char *const folders[] = {
		"Documents", "Library", "Library/Caches",
		"Library/Preferences", "tmp"
	};
	static struct space space;
	char from[1100], home[200], partial[220], path[1200];
	char uuid[64], app[128], count[16], size[16];
	struct stat info;
	int expected, needed, available;
	unsigned i;

	(void)unused;
	(void)PLAIN(PLAIN(objc_getClass("NSAutoreleasePool"), "alloc"), "init");
	snprintf(from, sizeof(from), "%s/payload", bundle);
	if (!note("home", uuid, sizeof(uuid)) || !note("name", app, sizeof(app)) ||
	    !note("count", count, sizeof(count)) ||
	    !note("size", size, sizeof(size))) {
		finished = true;
		return NULL;
	}
	expected = atoi(count);
	needed = atoi(size);
	snprintf(home, sizeof(home), APPS "/%s", uuid);
	snprintf(partial, sizeof(partial), "%s.partial", home);
	if (installed(app) || stat(home, &info) == 0) {
		say("install: it is there already\n");
		i = register_apps() > 0;
		sync();
		snprintf(status, sizeof(status), i ?
		    "Installed already, icon mended." :
		    "It is installed already.");
		finished = true;
		return NULL;
	}
	if (stat(partial, &info) == 0) {
		say("install: FAILED, %s is left from before\n", partial);
		snprintf(status, sizeof(status), "An unfinished copy is there.");
		finished = true;
		return NULL;
	}
	if (statfs(APPS, &space) != 0) {
		failed("measure", APPS);
		finished = true;
		return NULL;
	}
	available = (int)(space.available * space.block_size / 1024);
	say("install: %s needs %d KB, %d KB are free\n", app, needed, available);
	if (available < needed + SPARE) {
		say("install: FAILED, not enough space\n");
		snprintf(status, sizeof(status), "Not enough space.");
		finished = true;
		return NULL;
	}
	say("install: copying %d files\n", expected);
	if (copy_folder(from, partial)) {
		bool ok = true;

		for (i = 0; ok && i < sizeof(folders) / sizeof(folders[0]); i++) {
			snprintf(path, sizeof(path), "%s/%s", partial, folders[i]);
			ok = mkdir(path, 0755) == 0 || failed("make", path);
		}
		if (ok && (files != expected || files == 0))
			ok = failed("find every", from);
		if (ok && rename(partial, home) != 0)
			ok = failed("name", home);
		/* Only now: iOS then has to look what is there. */
		if (ok && stat(LIST, &info) == 0 &&
		    rename(LIST, LIST ".before") != 0)
			ok = failed("put away", LIST);
		if (ok)
			(void)register_apps();
		sync();
		if (ok) {
			say("install: done, %d files, %d KB\n", files, kilobytes);
			snprintf(status, sizeof(status),
			    "Done. Restart the iPod.");
		}
	}
	finished = true;
	return NULL;
}

static void
show(id self, SEL name, id timer)
{
	char text[256];

	(void)self; (void)name; (void)timer;
	if (finished)
		snprintf(text, sizeof(text), "%s", status);
	else
		snprintf(text, sizeof(text), "Installing: %d MB",
		    kilobytes / 1024);
	((void (*)(id, SEL, id))objc_msgSend)(label,
	    sel_registerName("setText:"),
	    CFStringCreateWithCString(NULL, text, 0x600));
}

static id
with_frame(const char *class, struct rect frame)
{
	return ((id (*)(id, SEL, struct rect))objc_msgSend)(
	    PLAIN(objc_getClass(class), "alloc"),
	    sel_registerName("initWithFrame:"), frame);
}

static void
send(id object, const char *name, id value)
{
	((void (*)(id, SEL, id))objc_msgSend)(object, sel_registerName(name),
	    value);
}

static void
launched(id self, SEL name, id application)
{
	id window = with_frame("UIWindow", (struct rect){ 0, 0, 320, 480 });
	pthread_t thread;

	(void)name;
	/* Not to be stopped halfway by the screen's going off. */
	send(application, "setIdleTimerDisabled:", (id)1);
	label = with_frame("UILabel", (struct rect){ 10, 200, 300, 60 });
	send(label, "setTextAlignment:", (id)1);
	send(window, "addSubview:", label);
	PLAIN(window, "makeKeyAndVisible");
	((id (*)(id, SEL, double, id, SEL, id, signed char))objc_msgSend)(
	    objc_getClass("NSTimer"), sel_registerName(
	    "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:"),
	    0.5, self, sel_registerName("show:"), NULL, 1);
	if (pthread_create(&thread, NULL, install, NULL) != 0)
		say("install: FAILED, no thread\n");
}

int
main(int argc, char **argv)
{
	id class;
	char *slash;

	(void)PLAIN(PLAIN(objc_getClass("NSAutoreleasePool"), "alloc"), "init");
	strlcpy(bundle, argv[0], sizeof(bundle));
	slash = strrchr(bundle, '/');
	if (slash != NULL)
		*slash = 0;
	class = objc_allocateClassPair(objc_getClass("NSObject"),
	    "InstallDelegate", 0);
	class_addMethod(class, sel_registerName(
	    "applicationDidFinishLaunching:"), (void *)launched, "v@:@");
	class_addMethod(class, sel_registerName("show:"), (void *)show, "v@:@");
	objc_registerClassPair(class);
	return UIApplicationMain(argc, argv, NULL,
	    CFStringCreateWithCString(NULL, "InstallDelegate", 0x600));
}
