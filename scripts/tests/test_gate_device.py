"""host_lease.gate_device: the gate GPU is detected per host, never a hardcoded card (owner 12-12: 'Hardcoding a specific gpu is asinine')."""
import pytest

from smoke_lib import host_lease

PC = ["amd radeon rx 7900 xtx"]   # 12-16: one XTX (the 2070 and the second XTX are gone)
OLD_PC = ["amd radeon rx 7900 xtx", "amd radeon rx 7900 xtx", "nvidia geforce rtx 2070"]
LAPTOP = ["nvidia geforce gtx 1050 ti", "intel(r) hd graphics 630"]


def test_pc_single_xtx_is_the_gate_gpu():
    assert host_lease.gate_device(PC, {}) == ("AMD", "amd radeon rx 7900 xtx")
    assert host_lease.gate_device(OLD_PC, {"MC2_GATE_GPU": "2070"}) == ("2070", "nvidia geforce rtx 2070")


def test_laptop_picks_its_discrete_gpu_over_the_igpu():
    assert host_lease.gate_device(LAPTOP, {}) == ("NVIDIA", "nvidia geforce gtx 1050 ti")


def test_single_gpu_host_uses_that_gpu():
    assert host_lease.gate_device(["amd radeon rx 6600"], {}) == ("AMD", "amd radeon rx 6600")
    assert host_lease.gate_device(["intel(r) uhd graphics"], {}) == ("intel", "intel(r) uhd graphics")


def test_two_cards_of_one_vendor_select_by_full_name():
    sel, name = host_lease.gate_device(["nvidia geforce gtx 1080", "nvidia geforce gtx 1060"], {})
    assert sel == name == "nvidia geforce gtx 1080"


def test_env_override_picks_the_named_card():
    assert host_lease.gate_device(PC, {"MC2_GATE_GPU": "xtx"}) == ("xtx", "amd radeon rx 7900 xtx")
    assert host_lease.gate_device(LAPTOP, {"MC2_GATE_GPU": "1050"}) == ("1050", "nvidia geforce gtx 1050 ti")


def test_explicit_override_that_is_missing_is_an_error():
    with pytest.raises(RuntimeError, match="MC2_GATE_GPU"):
        host_lease.gate_device(LAPTOP, {"MC2_GATE_GPU": "4090"})


def test_no_usable_gpu_fails_clearly():
    with pytest.raises(RuntimeError, match="no usable GPU"):
        host_lease.gate_device(["microsoft basic display adapter"], {})


def test_unreadable_adapter_list_is_unverified_not_an_error():
    assert host_lease.gate_device([], {}) == ("AMD", None)


def test_merge_gate_requires_the_detected_gpu(monkeypatch):
    import merge_gate
    monkeypatch.setattr(host_lease, "host_gpu_names", lambda: LAPTOP)
    monkeypatch.delenv("MC2_GATE_GPU", raising=False)
    merge_gate.GATE_GPU.clear()
    merge_gate.require_gate_gpu()
    assert merge_gate.GATE_GPU == {"selector": "NVIDIA", "name": "nvidia geforce gtx 1050 ti"}
    assert merge_gate.gate_env("tier1")["MC2_VK_DEVICE"] == "NVIDIA"
    monkeypatch.setattr(host_lease, "host_gpu_names", lambda: PC)
    assert merge_gate.gate_env("tier1")["MC2_VK_DEVICE"] == "AMD"
    monkeypatch.setattr(host_lease, "host_gpu_names", lambda: ["microsoft basic display adapter"])
    with pytest.raises(RuntimeError):
        merge_gate.require_gate_gpu()
    monkeypatch.setattr(host_lease, "host_gpu_names", lambda: None)
    with pytest.raises(RuntimeError, match="verified"):
        merge_gate.require_gate_gpu()


def test_host_gpu_names_retries_a_timed_out_read_and_never_caches_a_failure(monkeypatch):
    """merge-1217-141235: the one 20 s Win32_VideoController read timed out under load and the empty list was cached for the process, so
    merge_gate's tier1 failed 'adapter list unreadable'. A failed read is retried with a longer timeout, and a later call reads again."""
    from smoke_lib import crash_evidence
    monkeypatch.delenv(host_lease.PATH_ENV, raising=False)
    monkeypatch.setattr(host_lease, "_HOST_GPU_NAMES", None)
    monkeypatch.setattr(host_lease, "_HOST_GPU_FAILED_AT", float("-inf"))
    calls = []
    answers = [None, [{"Name": "AMD Radeon RX 7900 XTX"}]]
    monkeypatch.setattr(crash_evidence, "_gpu_info", lambda t: calls.append(t) or answers.pop(0))
    assert host_lease.host_gpu_names() == ["amd radeon rx 7900 xtx"] and calls == list(host_lease.HOST_GPU_READS)
    monkeypatch.setattr(host_lease, "_HOST_GPU_NAMES", None)
    calls.clear()
    monkeypatch.setattr(crash_evidence, "_gpu_info", lambda t: calls.append(t) or None)
    assert host_lease.host_gpu_names() is None and len(calls) == 2           # both reads failed
    assert host_lease.host_gpu_names() is None and len(calls) == 2           # within HOST_GPU_RETRY_S: no third read storm
    monkeypatch.setattr(host_lease, "_HOST_GPU_FAILED_AT", float("-inf"))
    monkeypatch.setattr(crash_evidence, "_gpu_info", lambda t: [{"Name": "AMD Radeon RX 7900 XTX"}])
    assert host_lease.host_gpu_names() == ["amd radeon rx 7900 xtx"]         # a later call reads again: a failure is never cached for good
