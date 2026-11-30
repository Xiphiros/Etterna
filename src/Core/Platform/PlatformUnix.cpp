#include "Platform.hpp"
#include "Core/Services/Locator.hpp"
#include "Etterna/Singletons/PrefsManager.h"
#include "Etterna/Globals/global.h"
#include "archutils/Unix/X11Helper.h"

#include <fmt/format.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <X11/Xlib.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cxxabi.h> // For UnexpectedExceptionHandler

// Translation unit specific functions
std::string
getX11UTF8String(Display* dpy, Window w, Atom p)
{
	Atom da, incr, type;
	int di;
	unsigned long size, dul;
	unsigned char* prop_ret = NULL;

	/* Dummy call to get type and size. */
	XGetWindowProperty(dpy,
					   w,
					   p,
					   0,
					   0,
					   False,
					   AnyPropertyType,
					   &type,
					   &di,
					   &dul,
					   &size,
					   &prop_ret);
	XFree(prop_ret);

	incr = XInternAtom(dpy, "INCR", False);
	if (type == incr)
		return ""; // printf("Data too large and INCR mechanism not
				   // implemented\n");

	/* Read the data in one go. */
	XGetWindowProperty(dpy,
					   w,
					   p,
					   0,
					   size,
					   False,
					   AnyPropertyType,
					   &da,
					   &di,
					   &dul,
					   &dul,
					   &prop_ret);

	// Store in std::string before cleanup
	std::string res = reinterpret_cast<const char*>(prop_ret);

	// Cleanup
	fflush(stdout);
	XFree(prop_ret);

	/* Signal the selection owner that we have successfully read the
	 * data. */
	XDeleteProperty(dpy, w, p);
	return res;
}

/* Catch unhandled C++ exceptions.  Note that this works in g++ even with
 * -fno-exceptions, in which case it'll be called if any exceptions are thrown
 * at all. */
void
UnexpectedExceptionHandler()
{
	std::type_info* pException = abi::__cxa_current_exception_type();
	char const* pName = pException->name();
	int iStatus = -1;
	char* pDem = abi::__cxa_demangle(pName, 0, 0, &iStatus);

	const std::string error =
	  ssprintf("Unhandled exception: %s", iStatus ? pName : pDem);
	sm_crash(error.c_str());
}

/* We can define these symbol to catch failed assert() calls.  This is only used
 * for library code that uses assert(). Internally we always use ASSERT, which
 * does this for all platforms, not just glibc. */
extern "C" {
void
__assert_fail(const char* assertion,
			  const char* file,
			  unsigned int line,
			  const char* function) throw()
{
	const std::string error =
	  ssprintf("Assertion failure: %s: %s", function, assertion);
	sm_crash(assertion);
}

void
__assert_perror_fail(int errnum,
					 const char* file,
					 unsigned int line,
					 const char* function) throw()
{
	const std::string error =
	  ssprintf("Assertion failure: %s: %s", function, strerror(errnum));
	sm_crash(strerror(errnum));
}
}

namespace Core::Platform {

void
init()
{
	std::set_terminate(UnexpectedExceptionHandler);
}

std::string
getSystem()
{
	static std::string result{};

	if (!result.empty()) {
		// prevent repeatedly calling this
		return result;
	}

	// Get system info
	std::string line;

	// We're reading /etc/os-release since a lot of distributions are using this
	// file.
	std::ifstream file{ "/etc/os-release" };
	while (std::getline(file, line)) { // Read line of cpu info
		auto delimLoc = line.find('=');
		auto label =
		  line.substr(0, delimLoc); // Get substring to only have key portion
		if (label.compare("PRETTY_NAME") != 0)
			continue; // If we have the wrong key, keep searching

		// Move past the quote and the space
		int startIndex = delimLoc + 2;

		// From the location after the first quote to before the last quote
		result = line.substr(startIndex, line.find_last_of('"') - startIndex);
		return result;
	}
	result = "Unknown";
	return result;
}

std::string
getArchitecture()
{
	// Get system info
	utsname info{};
	uname(&info);
	return info.machine;
}

std::string
getKernel()
{
	// Get system info
	utsname info{};
	uname(&info);
	return fmt::format("{} {}", info.sysname, info.release);
}

std::size_t
getSystemMemory()
{
	struct sysinfo info{};
	sysinfo(&info);
	return static_cast<std::size_t>(info.totalram);
}

std::string
getSystemCPU()
{
	// Read from /proc/cpuinfo
	std::string line;
	std::ifstream file{ "/proc/cpuinfo" };
	while (std::getline(file, line)) { // Read line of cpu info
		auto delimLoc = line.find(':');
		auto label = line.substr(
		  0, delimLoc - 1); // Get substring to only have key portion
		if (label.compare("model name") != 0)
			continue; // If we have the wrong key, keep searching
		return line.substr(delimLoc + 2, line.size() - 1);
	}
	return "Unknown";
}

std::string
getSystemGPU()
{
	return "Unknown";
}

Dimensions
getScreenDimensions()
{
	// Using X11 since it's currently a dependency, but is this the most
	// portable?
	auto display = XOpenDisplay(nullptr);
	auto screen = XDefaultScreen(display);
	unsigned width = XDisplayWidth(display, screen);
	unsigned height = XDisplayHeight(display, screen);
	return { width, height };
}

Dimensions
getWindowDimensions()
{
	auto width = static_cast<unsigned>(PREFSMAN->m_iDisplayHeight *
									   PREFSMAN->m_fDisplayAspectRatio);
	auto height = static_cast<unsigned>(PREFSMAN->m_iDisplayHeight);
	return { width, height };
}

std::string
getLanguage()
{
	// Since linux systems store language per user, and not the whole system,
	// we will get the user's preferred language.
	char* langRes = getenv("LANG");
	if (langRes == nullptr) {
		// Return "en" if "LANG" doesn't exist.
		Locator::getLogger()->warn("Environment variable \"LANG\" not found. "
								   "Using \"en\" for language.");
		return "en";
	}

	auto lang = std::string(langRes);
	auto res = lang.substr(0, 2); // First two characters should be a language
	return res;
}

bool
openWebsite(const std::string& url)
{
	// Escape double quotes.
	std::string url_escaped = url;
	size_t index = 0;
	while ((index = url_escaped.find('"', index)) != std::string::npos) {
		url_escaped.replace(
		  index, 1, "\\\""); // `1` is the length of the old `"`.
		index += 2;			 // `2` is the length of the new `\"`.
	}

	// xgd-open is the most portable command. Use in popular desktop
	// environments
	int resCode = system(fmt::format("xdg-open \"{}\"", url_escaped).c_str());
	if (resCode != 0) {
		Locator::getLogger()->warn(
		  "Unable to open url. xdg-open return code: {}. URL: {}",
		  resCode,
		  url);
		return false;
	}
	return true;
}

bool
openFolder(const ghc::filesystem::path& path)
{
	return openWebsite(path.string());
}

std::string
getClipboard()
{
	// Final string to be returned to user
	std::string res;

	// Get reference to display then clipboard
	Display* display = XOpenDisplay(nullptr);
	if (display == nullptr) {
		Locator::getLogger()->warn(
		  "Couldn't access clipboard. Can't open X Display.");
		return "";
	}

	Atom clipboard = XInternAtom(
	  display, "CLIPBOARD", 0); // Get a refernece to clipboard selection
	Window owner = XGetSelectionOwner(
	  display, clipboard); // Get refernece to clipboard selection owner
	if (owner == None)
		return ""; // If there is no owner, there is no clipboard. (None is X11
				   // null constant)

	// Create a small window to paste clipboard into
	Window root = RootWindow(display, DefaultScreen(display));
	Window target_window =
	  XCreateSimpleWindow(display, root, -10, -10, 1, 1, 0, 0, 0);
	Atom target_property = XInternAtom(display, "ETT_CLIPBOARD", 0);

	// Tell the owner we want a UTF8 string
	Atom utf8 = XInternAtom(display, "UTF8_STRING", 0);
	XConvertSelection(
	  display, clipboard, utf8, target_property, target_window, CurrentTime);

	// Event loop to want and check to see if the other application has
	// convereted the stirng as requested. We get notified on the
	// SelectionNotify event. If it is successful, we run the function that
	// calls gets the X11 property. If it is not, we return an empty string.
	XEvent ev;
	XSelectionEvent* sev;
	while (true) {
		XNextEvent(display, &ev);
		switch (ev.type) {
			case SelectionNotify:
				sev = (XSelectionEvent*)&ev.xselection;
				if (sev->property != None) {
					res =
					  getX11UTF8String(display, target_window, target_property);
					goto main; // Jump down to the outside of the infinite while
							   // loop.
				} else {
					return "";
				}
		}
	}
main: // Label to leave loop
	// At this point, we should have either returend an empty string, or
	// retrieved the properly convereted UTF-8 string.

	// Remove newline characters
	res.erase(std::remove(res.begin(), res.end(), '\n'),
			  res.end()); // Remove newlines
	res.erase(std::remove(res.begin(), res.end(), '\r'),
			  res.end()); // Remove carriage returns

	// Cleanup
	XDestroyWindow(display, target_window);
	XCloseDisplay(display);
	return res;
}

bool
setClipboardText(std::string text)
{
	Locator::getLogger()->warn(
	  "Core::Platform::setClipboardText not implemented");
	return false;
}

void
setCursorVisible(bool value)
{
	static std::optional<Cursor> pBlankCursor{};

	if (value) {
		XUndefineCursor(X11Helper::Dpy, X11Helper::Win);
	} else {
		if (!pBlankCursor.has_value()) {
			const char pBlank[] = { 0, 0, 0, 0, 0, 0, 0, 0 };
			Pixmap BlankBitmap = XCreateBitmapFromData(
			  X11Helper::Dpy, X11Helper::Win, pBlank, 8, 8);

			XColor black = { 0, 0, 0, 0, 0, 0 };
			pBlankCursor = XCreatePixmapCursor(
			  X11Helper::Dpy, BlankBitmap, BlankBitmap, &black, &black, 0, 0);
			XFreePixmap(X11Helper::Dpy, BlankBitmap);
		}

		XDefineCursor(X11Helper::Dpy, X11Helper::Win, pBlankCursor.value());
	}
}

ghc::filesystem::path
getExecutableDirectory()
{
	char locationBuffer[FILENAME_MAX] = { 0 };
	int maxSize = sizeof(locationBuffer);
	int bytesRead = std::min<int>(
	  readlink("/proc/self/exe", locationBuffer, maxSize), maxSize - 1);

	// Null-terminate (readlink doesn't do this)
	if (bytesRead > 0)
		locationBuffer[bytesRead] = '\0';

	// Remove last element of path
	char* lastForwardSlash = strrchr(&locationBuffer[0], '/');
	if (lastForwardSlash == NULL)
		return "";
	*lastForwardSlash = '\0';

	return locationBuffer;
}

ghc::filesystem::path
getAppDirectory()
{
	return getExecutableDirectory();
}

bool
isOtherInstanceRunning(int /*argc*/, char** /*argv*/)
{
	static int s_LockFd = -1;
	if (s_LockFd >= 0) {
		return false;
	}

	const std::string appDir = getAppDirectory().string();
	uint64_t hash = 14695981039346656037ULL;
	for (unsigned char ch : appDir) {
		hash ^= static_cast<uint64_t>(ch);
		hash *= 1099511628211ULL;
	}

	const char* runtimeDir = std::getenv("XDG_RUNTIME_DIR");
	const std::string lockDir = (runtimeDir != nullptr && runtimeDir[0] != '\0')
								  ? std::string(runtimeDir)
								  : std::string("/tmp");
	const std::string lockPath =
	  fmt::format("{}/etterna-{}-{:016x}.lock",
				  lockDir,
				  static_cast<unsigned long>(getuid()),
				  hash);

	const int fd = open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (fd < 0) {
		Locator::getLogger()->warn(
		  "Failed to open single-instance lock '{}': {}",
		  lockPath,
		  strerror(errno));
		return false;
	}

	int rc = -1;
	do {
		rc = flock(fd, LOCK_EX | LOCK_NB);
	} while (rc < 0 && errno == EINTR);

	if (rc == 0) {
		s_LockFd = fd;
		return false;
	}

	const int err = errno;
	close(fd);
	if (err == EWOULDBLOCK || err == EAGAIN) {
		Locator::getLogger()->info("Another Etterna instance holds lock '{}'",
								   lockPath);
		return true;
	}

	Locator::getLogger()->warn(
	  "Failed to acquire single-instance lock '{}': {}",
	  lockPath,
	  strerror(err));
	return false;
}

bool
boostPriority()
{
	Locator::getLogger()->warn("Core::Platform::boostPriority not implemented");
	return true;
}

bool
unboostPriority()
{
	Locator::getLogger()->warn(
	  "Core::Platform::unboostPriority not implemented");
	return true;
}

bool
requestUserAttention()
{
	Locator::getLogger()->warn("Core::Platform::flashWindow not implemented");
	return true;
}

static bool
setCloseOnExec(int fd)
{
	const int flags = fcntl(fd, F_GETFD);
	return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

static void
reapChildBlocking(pid_t pid, int& status)
{
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
}

int
runProcess(const ghc::filesystem::path& executable,
		   const std::vector<std::string>& args,
		   int timeoutMs)
{
	const std::string exeStr = executable.u8string();
	if (exeStr.empty()) {
		return -1;
	}

	int errPipe[2] = { -1, -1 };
	if (pipe(errPipe) != 0) {
		Locator::getLogger()->warn("Core::Platform::runProcess pipe failed: {}",
								   strerror(errno));
		return -1;
	}
	setCloseOnExec(errPipe[0]);
	setCloseOnExec(errPipe[1]);

	std::vector<char*> argv;
	argv.reserve(args.size() + 2);
	argv.push_back(const_cast<char*>(exeStr.c_str()));
	for (const auto& arg : args) {
		argv.push_back(const_cast<char*>(arg.c_str()));
	}
	argv.push_back(nullptr);

	const pid_t pid = fork();
	if (pid < 0) {
		close(errPipe[0]);
		close(errPipe[1]);
		Locator::getLogger()->warn("Core::Platform::runProcess fork failed: {}",
								   strerror(errno));
		return -1;
	}

	if (pid == 0) {
		close(errPipe[0]);
		const int devNull = open("/dev/null", O_RDONLY);
		if (devNull >= 0) {
			dup2(devNull, STDIN_FILENO);
			if (devNull != STDIN_FILENO) {
				close(devNull);
			}
		}
		execv(exeStr.c_str(), argv.data());
		const int err = errno;
		const ssize_t ignored = write(errPipe[1], &err, sizeof(err));
		(void)ignored;
		close(errPipe[1]);
		_exit(127);
	}

	close(errPipe[1]);
	int childErrno = 0;
	ssize_t nread = 0;
	do {
		nread = read(errPipe[0], &childErrno, sizeof(childErrno));
	} while (nread < 0 && errno == EINTR);
	close(errPipe[0]);

	int status = 0;
	if (nread > 0 && childErrno != 0) {
		reapChildBlocking(pid, status);
		Locator::getLogger()->warn(
		  "Core::Platform::runProcess execv failed for '{}': {}",
		  exeStr,
		  strerror(childErrno));
		return -1;
	}

	const auto deadline = std::chrono::steady_clock::now() +
						  std::chrono::milliseconds(std::max(timeoutMs, 0));
	while (true) {
		const pid_t waited = waitpid(pid, &status, WNOHANG);
		if (waited == pid) {
			return WIFEXITED(status) ? WEXITSTATUS(status) : -3;
		}
		if (waited < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			kill(pid, SIGTERM);
			const auto killDeadline =
			  std::chrono::steady_clock::now() + std::chrono::seconds(1);
			bool reaped = false;
			while (std::chrono::steady_clock::now() < killDeadline) {
				if (waitpid(pid, &status, WNOHANG) == pid) {
					reaped = true;
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			if (!reaped) {
				kill(pid, SIGKILL);
				reapChildBlocking(pid, status);
			}
			Locator::getLogger()->warn(
			  "Core::Platform::runProcess timed out after {} ms for '{}'",
			  timeoutMs,
			  exeStr);
			return -2;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
}

enum class FolderDialogStatus
{
	Selected,
	Cancelled,
	NotAvailable
};

static FolderDialogStatus
runFolderDialogCommand(const std::vector<std::string>& cmdArgs,
					   std::string& outSelected)
{
	if (cmdArgs.empty()) {
		return FolderDialogStatus::NotAvailable;
	}

	int outPipe[2] = { -1, -1 };
	int errPipe[2] = { -1, -1 };
	if (pipe(outPipe) != 0) {
		return FolderDialogStatus::NotAvailable;
	}
	if (pipe(errPipe) != 0) {
		close(outPipe[0]);
		close(outPipe[1]);
		return FolderDialogStatus::NotAvailable;
	}
	setCloseOnExec(outPipe[0]);
	setCloseOnExec(errPipe[0]);
	setCloseOnExec(errPipe[1]);

	std::vector<char*> argv;
	argv.reserve(cmdArgs.size() + 1);
	for (const auto& arg : cmdArgs) {
		argv.push_back(const_cast<char*>(arg.c_str()));
	}
	argv.push_back(nullptr);

	const pid_t pid = fork();
	if (pid < 0) {
		close(outPipe[0]);
		close(outPipe[1]);
		close(errPipe[0]);
		close(errPipe[1]);
		return FolderDialogStatus::NotAvailable;
	}

	if (pid == 0) {
		close(outPipe[0]);
		close(errPipe[0]);
		dup2(outPipe[1], STDOUT_FILENO);
		if (outPipe[1] != STDOUT_FILENO) {
			close(outPipe[1]);
		}
		const int devNull = open("/dev/null", O_RDWR);
		if (devNull >= 0) {
			dup2(devNull, STDIN_FILENO);
			dup2(devNull, STDERR_FILENO);
			if (devNull != STDIN_FILENO && devNull != STDERR_FILENO) {
				close(devNull);
			}
		}
		execvp(argv[0], argv.data());
		const int err = errno;
		const ssize_t ignored = write(errPipe[1], &err, sizeof(err));
		(void)ignored;
		close(errPipe[1]);
		_exit(127);
	}

	close(outPipe[1]);
	close(errPipe[1]);

	int childErrno = 0;
	ssize_t errRead = 0;
	do {
		errRead = read(errPipe[0], &childErrno, sizeof(childErrno));
	} while (errRead < 0 && errno == EINTR);
	close(errPipe[0]);

	if (errRead > 0 && childErrno != 0) {
		close(outPipe[0]);
		int status = 0;
		reapChildBlocking(pid, status);
		return FolderDialogStatus::NotAvailable;
	}

	std::string output;
	char buf[4096];
	constexpr size_t kMaxOutputBytes = 65536;
	while (output.size() < kMaxOutputBytes) {
		const ssize_t n = read(outPipe[0], buf, sizeof(buf));
		if (n > 0) {
			const size_t take =
			  std::min(static_cast<size_t>(n), kMaxOutputBytes - output.size());
			output.append(buf, take);
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			break;
		}
	}
	close(outPipe[0]);

	int status = 0;
	reapChildBlocking(pid, status);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		return FolderDialogStatus::Cancelled;
	}

	while (!output.empty() &&
		   (output.back() == '\n' || output.back() == '\r')) {
		output.pop_back();
	}
	if (output.empty()) {
		return FolderDialogStatus::Cancelled;
	}
	outSelected = std::move(output);
	return FolderDialogStatus::Selected;
}

std::string
browseForFolder(const std::string& title, const std::string& initialPath)
{
	std::string startDir;
	if (!initialPath.empty()) {
		std::error_code ec;
		const auto p = ghc::filesystem::u8path(initialPath);
		if (ghc::filesystem::is_directory(p, ec) && !ec) {
			auto canon = ghc::filesystem::weakly_canonical(p, ec);
			if (ec || canon.empty()) {
				ec.clear();
				canon = ghc::filesystem::absolute(p, ec);
			}
			if (!ec && !canon.empty()) {
				startDir = canon.u8string();
			}
		}
	}
	if (startDir.empty()) {
		std::error_code ec;
		const char* home = getenv("HOME");
		const ghc::filesystem::path fallback =
		  (home != nullptr && *home != '\0') ? ghc::filesystem::u8path(home)
											 : ghc::filesystem::path(".");
		auto canon = ghc::filesystem::weakly_canonical(fallback, ec);
		if (ec || canon.empty()) {
			ec.clear();
			canon = ghc::filesystem::absolute(fallback, ec);
		}
		startDir = (!ec && !canon.empty()) ? canon.u8string() : "/";
	}
	if (startDir.empty() || startDir.front() != '/') {
		startDir = "/";
	}

	const std::string safeTitle = title.empty() ? "Select folder" : title;
	std::string selected;

	const auto kdialogRes = runFolderDialogCommand(
	  { "kdialog", "--getexistingdirectory", startDir, "--title", safeTitle },
	  selected);
	if (kdialogRes == FolderDialogStatus::Selected) {
		return selected;
	}
	if (kdialogRes == FolderDialogStatus::Cancelled) {
		return "";
	}

	std::string zenityStart = startDir;
	if (!zenityStart.empty() && zenityStart.back() != '/') {
		zenityStart.push_back('/');
	}
	const auto zenityRes =
	  runFolderDialogCommand({ "zenity",
							   "--file-selection",
							   "--directory",
							   "--title=" + safeTitle,
							   "--filename=" + zenityStart },
							 selected);
	if (zenityRes == FolderDialogStatus::Selected) {
		return selected;
	}
	return "";
}
}
