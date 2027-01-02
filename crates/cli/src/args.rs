//! The command line. xtask includes this file to write howdy-next(1).

use clap::{Args, CommandFactory, Parser};
use clap_complete::{Generator, Shell};
use howdy_next_config::DevicePath;
use howdy_next_files::UserName;
use std::{
    io::{self, Write},
    path::PathBuf,
};

#[derive(Debug, Parser)]
#[command(name = "howdy-next", version, about)]
pub enum Cli {
    /// Capture one face and add an enrollment. Neither RGB nor IR proves liveness.
    Add {
        #[command(flatten)]
        options: Mutation,
        /// Label to use instead of prompting (automatic with -y).
        label: Option<String>,
    },
    /// List enrollment IDs, creation times and labels.
    List(Target),
    /// Remove one enrollment by its ID.
    Remove {
        #[command(flatten)]
        options: Mutation,
        /// Number shown by list.
        #[arg(value_parser = enrollment_id)]
        id: u32,
    },
    /// Delete all enrollments for an account, including damaged data.
    Clear(Mutation),
    /// Diagnose the camera and configuration live, without authenticating, until you quit.
    Test(TestOptions),
    #[cfg(feature = "gui")]
    #[command(hide = true)]
    Renderer { uid: u32, gid: u32 },
    /// Write shell completions to standard output.
    Completions { shell: Shell },
}

#[derive(Debug, Args)]
pub struct Target {
    /// Target account (required without a verified non-root invoking user).
    #[arg(short = 'U', long, value_hint = clap::ValueHint::Username)]
    pub user: Option<UserName>,
}

#[derive(Debug, Args)]
pub struct Mutation {
    #[command(flatten)]
    pub target: Target,
    /// Proceed without an interactive prompt.
    #[arg(short, long)]
    pub yes: bool,
}

/// Write the completions without hidden commands, which `clap_complete` would offer.
pub fn completions(shell: Shell, out: &mut dyn Write) -> io::Result<()> {
    let cli = Cli::command();
    let visible = cli
        .get_subcommands()
        .filter(|command| !command.is_hide_set());
    let mut definition = clap::Command::new("howdy-next")
        .bin_name("howdy-next")
        .version(env!("CARGO_PKG_VERSION"))
        .subcommands(visible.cloned());
    definition.build();
    let mut script = Vec::new();
    shell.try_generate(&definition, &mut script)?;
    if shell == Shell::Bash {
        // The generator misnames the commands of a program with a hyphen, and offers files for
        // account names.
        let mut text = String::from_utf8(script)
            .map_err(io::Error::other)?
            .replace("howdy__subcmd__next", "howdy__next");
        for option in ["--user", "-U"] {
            let files = format!("{option})\n                    COMPREPLY=($(compgen -f ");
            text = text.replace(&files, &files.replace("-f ", "-u "));
        }
        script = text.into_bytes();
    }
    out.write_all(&script)
}

fn enrollment_id(value: &str) -> Result<u32, &'static str> {
    value
        .parse::<u32>()
        .ok()
        .filter(|n| n.to_string() == value)
        .ok_or("expected the decimal ID shown by list")
}

#[derive(Debug, Args)]
pub struct TestOptions {
    /// Compare test frames against this account instead of the verified invoking user.
    #[arg(short = 'U', long, value_hint = clap::ValueHint::Username)]
    pub user: Option<UserName>,
    /// Override the configured V4L2 device for this test only.
    #[arg(long)]
    pub device: Option<DevicePath>,
    /// Print live diagnostics instead of opening the preview window.
    #[cfg(feature = "gui")]
    #[arg(long, conflicts_with = "snapshot")]
    pub headless: bool,
    /// Save one frame privately at a new absolute .jpg or .jpeg path, then exit.
    #[arg(long, value_name = "FILE")]
    pub snapshot: Option<PathBuf>,
}
