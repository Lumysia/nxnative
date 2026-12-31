# The fork's own host tests, and what its changes add to the dependencies of upstream's. Makefile includes this file last
# A test here is t_<name>.c with a build rule below; its name in FORK_TESTS makes `make run` run it, and `make run-<name>` runs it alone
FORK_TESTS = account_online audio_sv bcat core_sv device_sv device_uid end_sweep launch_screen localplay memscan menu_fold_mac net_sv net_sv_lan net_tunnels nettrace online save_store_end save_sync_users vlan vlan_net
run: $(FORK_TESTS:%=run-%)
.PHONY: $(FORK_TESTS:%=run-%)
$(filter-out run-net_sv_lan,$(FORK_TESTS:%=run-%)): run-%: $(B)/t_%
	TMPDIR="$(abspath $(B))" $< $(QUIET)
run-net_sv_lan: $(B)/t_net_sv
	$< --lan $(QUIET)

FORK_CC = $(CLANG) -O1 -g -Wall -Werror -Wno-unused-function -I.. $(GINC)
FORK_ASAN = $(FORK_CC) $(if $(findstring -fsanitize,$(SAN)),,-fsanitize=address,undefined)
FORK_HLE = ../hle.h ../dm.h ../sf_table.h $(wildcard ../fork_*.h) $(GAME_H)
FORK_SF = sf_request.h sf_table_check.h ../hle_sf.c $(FORK_HLE)
FORK_USERS = ../hle_account.c ../hle_account_users.c ../account_users.h ../hle_bigstack.c

$(B)/t_account_online: t_account_online.c sf_stubs.h ../online.h ../front.h $(FORK_USERS) $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_account_online.c ../hle_account_users.c ../hle_bigstack.c
$(B)/t_audio_sv: t_audio_sv.c ../hle_audio.c ../hle_audio_sv.c ../audio_input.c ../audio_input.h ../hle_bigstack.c $(FORK_SF) | $(B)
	$(FORK_ASAN) -o $@ t_audio_sv.c ../hle_bigstack.c ../audio_input.c -framework AudioToolbox -framework CoreAudio -framework CoreFoundation
$(B)/t_bcat: t_bcat.c ../hle_bcat.c ../online.h $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_bcat.c
$(B)/t_core_sv: t_core_sv.c ../hle_time.c $(FORK_USERS) $(FORK_SF) | $(B)
	$(FORK_ASAN) -o $@ t_core_sv.c ../hle_account_users.c ../hle_bigstack.c -framework CoreFoundation
$(B)/t_device_sv: t_device_sv.c ../hle_ldn.c ../hle_lp2p_sv.c ../hle_vi_sv.c ../hle_nvdrv.c ../net_socket.h $(FORK_SF) | $(B)
	$(FORK_ASAN) -o $@ t_device_sv.c
$(B)/t_device_uid: t_device_uid.c ../hle_account_users.c ../account_users.h ../fork_account_uids.h | $(B)
	$(FORK_ASAN) -o $@ t_device_uid.c ../hle_account_users.c
# Without the sanitizers: ASan starts each thread inside its own library, where the sweep rightly holds none
$(B)/t_end_sweep $(B)/libend_sweep_app.dylib $(B)/ended/t_end_sweep: override SAN =
$(B)/libend_sweep_app.dylib: t_end_sweep.c | $(B)
	$(FORK_CC) -DEND_SWEEP_APP -dynamiclib "-Wl,-install_name,$(abspath $(B))/libend_sweep_app.dylib" -o $@ t_end_sweep.c
$(B)/ended/t_end_sweep: t_end_sweep.c | $(B)
	mkdir -p $(B)/ended
	$(FORK_CC) -DEND_SWEEP_APP -dynamiclib "-Wl,-install_name,$(abspath $(B))/ended/t_end_sweep" -o $@ t_end_sweep.c
$(B)/t_end_sweep: t_end_sweep.c ../hle_dormant.c ../hle_lifecycle.c ../fork_session_end.h $(B)/libend_sweep_app.dylib $(B)/ended/t_end_sweep $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_end_sweep.c ../hle_lifecycle.c $(B)/libend_sweep_app.dylib
$(B)/t_launch_screen: t_launch_screen.c ../hle_lifecycle.c ../front.h ../front_mac.m ../../ios/Sources/front_ios.m $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_launch_screen.c ../hle_lifecycle.c -Wl,-undefined,dynamic_lookup
$(B)/t_menu_fold_mac: t_menu_fold_mac.m ../fork_menu_fold.h | $(B)
	$(FORK_ASAN) -fobjc-arc -o $@ t_menu_fold_mac.m -framework Cocoa
$(B)/t_localplay: t_localplay.c ../hle_localplay.c ../localplay.h | $(B)
	$(FORK_ASAN) -o $@ t_localplay.c ../hle_localplay.c
$(B)/t_memscan: t_memscan.c ../hle_memscan.c ../hle_control.c $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_memscan.c
$(B)/t_net_sv: t_net_sv.c ../hle_net_sv.c ../ssl_backend.h ../online.h $(NET_SRC) $(FORK_SF) | $(B)
	$(FORK_ASAN) -o $@ t_net_sv.c ../hle_net_backend.c ../hle_net_resolve.c
$(B)/t_net_tunnels: t_net_tunnels.c ../fork_net_tunnels.h | $(B)
	$(FORK_ASAN) -o $@ t_net_tunnels.c
$(B)/t_nettrace: t_nettrace.c ../hle_nettrace.c ../hle_localplay.c ../localplay.h ../hle_bigstack.c $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_nettrace.c ../hle_nettrace.c ../hle_localplay.c ../hle_bigstack.c
$(B)/t_online: t_online.c ../hle_online.c ../online.h ../net_socket.h $(FORK_HLE) | $(B)
	$(CLANG) -O1 -Wno-unused-function -I.. $(GINC) -o $@ t_online.c
$(B)/t_save_store_end: t_save_store_end.c ../save_sync.c ../save_sync.h ../session_end.h $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_save_store_end.c ../save_sync.c
$(B)/t_save_sync_users: t_save_sync_users.c ../save_sync.c ../save_sync.h $(FORK_HLE) | $(B)
	$(FORK_CC) -o $@ t_save_sync_users.c
$(B)/t_vlan: t_vlan.c ../hle_net_vlan.c ../net_vlan.h ../session_end.h | $(B)
	$(FORK_ASAN) -o $@ t_vlan.c ../hle_net_vlan.c
$(B)/t_vlan_net: t_vlan_net.c ../hle_net_vlan.c ../net_vlan.h $(NET_SRC) $(FORK_HLE) | $(B)
	$(FORK_ASAN) -o $@ t_vlan_net.c ../hle_net_backend.c ../hle_net_vlan.c ../hle_net_resolve.c

UPSTREAM_TESTS = account account_save audren_sv codec_opus fs language ldn mii net net_resolve nfc nro pctl save_sync save_sync_metadata session_events sf shared_font system_event time
$(UPSTREAM_TESTS:%=$(B)/t_%): $(FORK_SF) sf_stubs.h ../session_end.h ../online.h
$(B)/t_hid $(B)/t_hid_tsan: fork_account_stubs.h fork_hid_tests.h sf_stubs.h $(FORK_HLE)
$(B)/t_sf: ../hle_npns_sv.c ../hle_app_sv.c ../hle_am_sv.c

SF_TESTS = audio_sv codec_opus core_sv device_sv net_sv pctl shared_font
$(SF_TESTS:%=$(B)/t_%): fork_sf_stubs.c
$(SF_TESTS:%=$(B)/t_%): CLANG += fork_sf_stubs.c
# Every failing test shows in one run
MAKEFLAGS += -k
