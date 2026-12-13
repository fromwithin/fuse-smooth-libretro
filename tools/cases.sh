# Test cases shared by regress.sh and armmatrix.sh: content in testdata/,
# frames, testfe options. An underscore in a fuse_machine value stands for
# a space ("Spectrum_128K" is "Spectrum 128K").
cases=(
 "slow.sna 600 -report 100"
 "slow.sna 600 -report 100 fuse_game_rate=25"
 "slow.sna 600 -report 100 fuse_game_rate=12"
 "slow.sna 600 -report 100 fuse_game_rate=25 fuse_game_speed_dynamic=disabled"
 "slow.sna 300 -serialtest 120 fuse_game_rate=17"
 "slow.sna 200 -reload 3"
 "3d.sna 1500 -report 250 fuse_game_rate=6"
 "3d.sna 1500 -report 250 fuse_game_rate=6 fuse_game_speed_dynamic=disabled"
 "3dh.sna 1500 -report 250 fuse_game_rate=6"
 "ay.sna 400 -report 100 fuse_machine=Spectrum_128K fuse_ay_stereo_separation=acb"
 "tone.sna 300 -report 100 fuse_machine=Spectrum_128K fuse_game_rate=25"
 "beep.sna 300 -report 100 fuse_game_rate=25 fuse_speaker_type=automatic"
 "prog.tap 1500 -report 500"
 "prog.tzx 1500 -report 500 fuse_machine=Spectrum_128K fuse_game_rate=25"
 "prog.zip 2500 -report 500 fuse_machine=Spectrum_+3"
 "prog.tap 1500 -report 500 fuse_machine=Timex_TC2068"
)

# case_args "CASE": sets the array args to testfe's arguments after the core
case_args() {
  local w; args=()
  set -- $1
  args+=("$DATA/$1"); shift
  for w; do
    case $w in fuse_machine=*) w=${w//_/ }; w=fuse_machine=${w#fuse machine=};; esac
    args+=("$w")
  done
}

# run_testfe TESTFE-COMMAND... : the lines that should match between cores
run_testfe() {
  (cd "$RUN" && "$@" -quiet 2>&1 | grep -E "^(frame|SUMMARY|SERIAL|RELOAD)")
}
