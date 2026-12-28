#include "support/invoking_user.hpp"
#include "support/invoking_user_env.hpp"
#include "support_testing/forge_capability.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <pwd.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>

namespace {

	using howdy::test::Expect;

	struct PasswdFixture {
		uid_t       uid;
		gid_t       gid;
		std::string name;
		std::string home;
		std::string shell;
	};

	auto CurrentPasswdFixture() -> std::optional<PasswdFixture> {
		const passwd *pwd = getpwuid(getuid());
		if (pwd == nullptr || pwd->pw_name == nullptr || std::string_view(pwd->pw_name).empty()) {
			return std::nullopt;
		}
		return PasswdFixture{
		    .uid   = pwd->pw_uid,
		    .gid   = pwd->pw_gid,
		    .name  = pwd->pw_name,
		    .home  = pwd->pw_dir != nullptr ? pwd->pw_dir : "",
		    .shell = pwd->pw_shell != nullptr ? pwd->pw_shell : "",
		};
	}

	struct ScopedWrapperEnvironment {
		howdy::test::ScopedEnvironmentVariable sudo_user{
		    howdy::native::kSudoUserEnvironmentVariable};
		howdy::test::ScopedEnvironmentVariable sudo_uid{howdy::native::kSudoUidEnvironmentVariable};
		howdy::test::ScopedEnvironmentVariable sudo_gid{howdy::native::kSudoGidEnvironmentVariable};
		howdy::test::ScopedEnvironmentVariable doas_user{
		    howdy::native::kDoasUserEnvironmentVariable};
		howdy::test::ScopedEnvironmentVariable pkexec_uid{
		    howdy::native::kPkexecUidEnvironmentVariable};
	};

	auto ExpectResolved(const howdy::native::InvokingIdentityResult &result,
	                    const PasswdFixture &fixture, std::string_view description) -> bool {
		return Expect(
		    result.status == howdy::native::InvokingIdentityStatus::kResolved &&
		        result.user.has_value() && result.user->Uid() == fixture.uid &&
		        result.user->Gid() == fixture.gid && result.user->Name() == fixture.name &&
		        result.user->Home() == fixture.home && result.user->Shell() == fixture.shell,
		    description);
	}

	auto RunInvokingIdentityTests() -> bool {
		const auto fixture = CurrentPasswdFixture();
		if (!fixture.has_value()) {
			return Expect(false, "resolver obtains a passwd fixture");
		}

		ScopedWrapperEnvironment environment;
		const auto               clear = [&environment] -> void {
			environment.sudo_user.Unset();
			environment.sudo_uid.Unset();
			environment.sudo_gid.Unset();
			environment.doas_user.Unset();
			environment.pkexec_uid.Unset();
		};
		bool        ok         = true;
		const auto &user       = *fixture;
		const auto  no_wrapper = howdy::native::ResolveInvokingIdentity();
		ok &=
		    Expect(no_wrapper.status == howdy::native::InvokingIdentityStatus::kNoWrapperIdentity &&
			           !no_wrapper.user.has_value(),
			       "no wrapper metadata is represented explicitly");

		environment.doas_user.Set(user.name);
		ok &= ExpectResolved(howdy::native::ResolveInvokingIdentity(), user,
		                     "valid doas identity resolves passwd fields");

		clear();
		environment.doas_user.Set(user.name);
		environment.sudo_gid.Set("0");
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kConflicting,
		             "doas and sudo GID metadata conflicts");

		clear();
		environment.doas_user.Set(user.name);
		environment.sudo_user.Set("forged-user");
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kConflicting,
		             "doas and sudo username metadata conflicts");

		clear();
		environment.sudo_user.Set(user.name);
		environment.sudo_uid.Set(std::to_string(user.uid));
		environment.sudo_gid.Set(std::to_string(user.gid));
		ok &= ExpectResolved(howdy::native::ResolveInvokingIdentity(), user,
		                     "valid sudo tuple resolves passwd fields");

		environment.sudo_user.Set("forged-user");
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kInvalid,
		             "mismatched sudo username is rejected");

		environment.sudo_user.Set(user.name);
		const auto different_uid = user.uid == 0 ? static_cast<uid_t>(1) : static_cast<uid_t>(0);
		environment.sudo_uid.Set(std::to_string(different_uid));
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kInvalid,
		             "mismatched sudo UID is rejected");

		environment.sudo_uid.Set(std::to_string(user.uid));
		const auto different_gid = user.gid == 0 ? static_cast<gid_t>(1) : static_cast<gid_t>(0);
		environment.sudo_gid.Set(std::to_string(different_gid));
		auto alternate_user = user;
		alternate_user.gid  = different_gid;
		ok &= ExpectResolved(howdy::native::ResolveInvokingIdentity(), alternate_user,
		                     "alternate sudo GID preserves invoking group context");

		const auto gid_overflow = std::to_string(std::numeric_limits<gid_t>::max()) + "0";
		for (const auto &gid :
		     std::array<std::string, 4>{"not-a-number", "-1", " 1", gid_overflow}) {
			environment.sudo_gid.Set(gid);
			ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
			                 howdy::native::InvokingIdentityStatus::kInvalid,
			             "malformed sudo GID is rejected");
		}

		clear();
		for (const auto &metadata : std::array<std::pair<const char *, std::string>, 4>{
		         std::pair{howdy::native::kSudoUserEnvironmentVariable, user.name},
		         std::pair{howdy::native::kSudoUidEnvironmentVariable, std::to_string(user.uid)},
		         std::pair{howdy::native::kSudoGidEnvironmentVariable, std::to_string(user.gid)},
		         std::pair{howdy::native::kSudoUidEnvironmentVariable, "not-a-number"},
		     }) {
			const howdy::test::ScopedEnvironmentVariable variable(metadata.first, metadata.second);
			ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
			                 howdy::native::InvokingIdentityStatus::kInvalid,
			             "partial or malformed sudo metadata is rejected");
		}

		environment.sudo_user.Set(user.name);
		environment.sudo_uid.Set("not-a-number");
		environment.doas_user.Set(user.name);
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kConflicting,
		             "malformed sudo metadata never falls back to doas");

		clear();
		environment.pkexec_uid.Set(std::to_string(user.uid));
		ok &= ExpectResolved(howdy::native::ResolveInvokingIdentity(), user,
		                     "valid pkexec UID resolves passwd fields");

		environment.sudo_uid.Set("0");
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kConflicting,
		             "pkexec and sudo metadata conflicts");

		clear();
		environment.doas_user.Set("");
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kInvalid,
		             "empty doas user is rejected");

		environment.doas_user.Set("no-such-user-xyz");
		ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
		                 howdy::native::InvokingIdentityStatus::kInvalid,
		             "unknown doas user is rejected");

		clear();
		for (const auto &uid : std::array<std::string, 3>{
		         "not-a-number",
		         "-1",
		         "999999999999999999999999",
		     }) {
			environment.pkexec_uid.Set(uid);
			ok &= Expect(howdy::native::ResolveInvokingIdentity().status ==
			                 howdy::native::InvokingIdentityStatus::kInvalid,
			             "malformed pkexec UID is rejected");
		}

		ok &= Expect(!howdy::native::ParseUidEnv("+1").has_value(),
		             "UID parser rejects signed values");
		ok &=
		    Expect(!howdy::native::ParseGidEnv(" 1").has_value(), "GID parser rejects whitespace");
		ok &= Expect(!howdy::native::ParseUidEnv("999999999999999999999999").has_value(),
		             "UID parser rejects overflow");
		return ok;
	}

	auto TestUnknownUid() -> int {
		constexpr uid_t uid = std::numeric_limits<uid_t>::max() - 1;
		errno               = 0;
		if (getpwuid(uid) != nullptr) {
			return howdy::test::Skip("the highest usable UID has a passwd entry").exit_code;
		}
		if (!Expect(errno == 0 || errno == ENOENT, "look up unmapped UID")) {
			return 1;
		}
		ScopedWrapperEnvironment environment;
		environment.pkexec_uid.Set(std::to_string(uid));
		return Expect(howdy::native::ResolveInvokingIdentity().status ==
		                  howdy::native::InvokingIdentityStatus::kInvalid,
		              "unknown pkexec UID is rejected")
		           ? 0
				   : 1;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc != 1) {
		return argc == 2 && std::string_view(std::span(argv, 2U).back()) == "--unknown-uid"
		           ? TestUnknownUid()
				   : 1;
	}
	bool ok = true;
	ok &= RunInvokingIdentityTests();

	const howdy::test::ScopedEnvironmentVariable runtime_dir("XDG_RUNTIME_DIR",
	                                                         "/tmp/stale-runtime");
	const howdy::test::ScopedEnvironmentVariable dbus_bus("DBUS_SESSION_BUS_ADDRESS",
	                                                      "unix:path=/tmp/stale-bus");
	const howdy::test::ScopedEnvironmentVariable wayland_socket("WAYLAND_SOCKET",
	                                                            "stale-wayland-fd");

	const howdy::test::ScopedEnvironmentVariable config_home("XDG_CONFIG_HOME",
	                                                         "/tmp/stale-config");
	const howdy::test::ScopedEnvironmentVariable cache_home("XDG_CACHE_HOME", "/tmp/stale-cache");
	const howdy::test::ScopedEnvironmentVariable data_home("XDG_DATA_HOME", "/tmp/stale-data");
	const howdy::test::ScopedEnvironmentVariable state_home("XDG_STATE_HOME", "/tmp/stale-state");
	const howdy::test::ScopedEnvironmentVariable home_var("HOME", "/stale/home");
	const howdy::test::ScopedEnvironmentVariable user_var("USER", "stale-user");
	const howdy::test::ScopedEnvironmentVariable logname_var("LOGNAME", "stale-user");
	const howdy::test::ScopedEnvironmentVariable shell_var("SHELL", "/stale/shell");

	using howdy::native::support_testing::InvokingUserTestAccess;
	const auto user = InvokingUserTestAccess::ForgeForTest({
	    .uid   = static_cast<uid_t>(-1),
	    .name  = "reset-user",
	    .home  = "/path/that/does/not/exist",
	    .shell = "/bin/reset-shell",
	});

	howdy::native::ResetInvokingUserGuiEnvironment(user);

	ok &= Expect(std::getenv("XDG_RUNTIME_DIR") == nullptr,
	             "stale XDG_RUNTIME_DIR is cleared when runtime dir is unavailable");
	ok &= Expect(std::getenv("DBUS_SESSION_BUS_ADDRESS") == nullptr,
	             "stale DBUS session bus address is cleared when bus is unavailable");
	ok &= Expect(std::getenv("WAYLAND_SOCKET") == nullptr,
	             "stale Wayland socket is cleared during GUI environment preparation");
	for (const char *name :
	     {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"}) {
		ok &= Expect(std::getenv(name) == nullptr,
		             std::string("stale ") + name + " is cleared for the invoking user");
	}
	const auto env_is = [](const char *name, std::string_view expected) -> bool {
		const char *value = std::getenv(name);
		return value != nullptr && value == expected;
	};
	ok &= Expect(env_is("HOME", user.Home()), "HOME comes from the invoking user");
	ok &= Expect(env_is("USER", user.Name()) && env_is("LOGNAME", user.Name()),
	             "USER and LOGNAME come from the invoking user");
	ok &= Expect(env_is("SHELL", user.Shell()), "SHELL comes from the invoking user");

	howdy::native::ResetInvokingUserEnvironment(InvokingUserTestAccess::ForgeForTest({}));
	ok &= Expect(std::getenv("USER") == nullptr && std::getenv("LOGNAME") == nullptr,
	             "empty invoking user name unsets USER and LOGNAME");

	return ok ? 0 : 1;
}
