#!/usr/bin/env python3
"""Bounded read-only observation of an identified driver boot. Emit JSON lines."""
import argparse
import datetime
import json
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = 'org.flanydev.driver.RTL8822CSkywalk'
DEBUG_PREFIX = 'RTL8822C.Debug.'


def debug_keys(names):
    return tuple(DEBUG_PREFIX + name for name in names.split())


FIELDS = debug_keys('''
    Power.RequestedState
    Power.TransitionStatus
    Power.DownCount
    Power.DownStatus
    Power.UpCount
    Power.UpStatus
    Power.AckCount
    Power.AckStatus
    Country.ReloadHandled
    Country.WCLCount
    Country.WCLCode
    Country.Fallback
    Country.FallbackSource
    Country.Requested
    Country.System
    Country.Applied
    RateControl.HtNegotiated
    RateControl.VhtNegotiated
    RateControl.WidthMHz
    RateControl.Center
    RateControl.PrimaryIndex
    RateControl.ShortGI
    RateControl.RateId
    RateControl.RaMask
    Radio.Requests
    Radio.Requested
    Radio.Status
    Scan.Cache.ResultCount
    Scan.Cache.PlannedVisits
    Scan.Cache.DwellMs
    Scan.Cache.CompletedChannels
    Scan.Cache.HomeRestored
    Scan.Cache.DurationMs
    Scan.Cache.HardwareStatus
    Scan.Completion.DeliveredGeneration
    Scan.Completion.CompletionAccepted
    Join.Admission.DecodeStatus
    Join.Admission.NeedsBeacon
    Join.Admission.BeaconConfirmed
    Join.Failure.Generation
    Join.Failure.Channel
    Join.Failure.Associated
    Join.Failure.WaitingForProof
    Join.Failure.Outcome
    Join.Failure.PeerReason
    Join.Failure.Status
    Join.Failure.Handled
    Join.Transaction.State
    Join.Transaction.Outcome
    Join.Transaction.CompletionStatus
    Join.Transaction.CompletionExtended
    Join.Transaction.CompletionHandled
    Join.Transaction.PeerReason
    Join.Admission.KeyCipher
    Join.Admission.KeyLength
    Join.Admission.RSNLength
    Join.Admission.AuthUpper
    Join.Admission.AuthContext
    Join.Admission.RSNXELength
    Join.Admission.Candidates
    Join.Admission.Status
    Join.Admission.LocalCountry
    Join.Admission.ChannelAllowed
    Join.Admission.CountryAccepted
    Join.Admission.PowerValid
    Radio.TxPowerMatched
    Radio.TxPowerRefA
    Radio.TxPowerRefB
    Security.State
    Security.LastState
    Security.LastM2Sent
    Security.LastMicFailures
    Security.MicFailures
    Security.ReplayDrops
    Security.GroupUpdates
    Join.Admission.SelectedChannel
    Join.Admission.State
    Management.Tx.Attempts
    Management.Tx.Submitted
    Join.Request.Status
    Rx.Service.EntryOpen
    Interrupts.MsiRegistered
    Interrupts.MsiServices
    Interrupts.MsiWatchdogEvents
    Interrupts.MsiDelivering
    Rx.Ring.OverflowLatched
    Rx.Ring.SyncFailures
    Rx.Ring.InvalidIndex
    Rx.Schedule.MaxPollGapMs
    Rx.Schedule.PollIntervalMs
    Data.TxPackets
    Data.TxFull
    Data.TxDrops
    Data.TxFaulted
    Data.TxReclaimed
    Data.Active
    Data.RxDelivered
    Data.RxDropEnqueue
    Data.TxCompletedPackets
    Data.TxQueueRestarts
    Data.TxCompletionError
    Link.Connected
    Join.Request.Attempt
    Join.Request.LastRejectStatus
    Join.Request.LastRejectedAttempt
    Join.Unsupported.Attempt
    Join.Unsupported.Status
    Join.Unsupported.AuthLower
    Join.Unsupported.AuthUpper
    Join.Unsupported.AuthContext
    Join.Unsupported.ExtraAuth
    Join.Unsupported.Candidates
    Join.Unsupported.KeyCipher
    Join.Unsupported.KeyLength
    Join.Unsupported.RSNLength
    Join.Unsupported.RSNXELength
    Join.Unsupported.SelectedChannel
    Join.Unsupported.LocalCountry
    Join.Unsupported.ChannelAllowed
    Join.Unsupported.CountryAccepted
    Join.Unsupported.PowerValid
    Data.RxLegacyFrames
    Data.RxVhtFrames
    RateControl.ReportMbps
    Data.RxHtFrames
    BlockAck.TxRequests
    BlockAck.TxResponses
    BlockAck.TxMaxSubframes
    BlockAck.TxAmpduEligible
    BlockAck.RxEstablished
    BlockAck.RxAccepted
    BlockAck.RxAgreementFrames
''')
PROVIDER = debug_keys('''
    Startup.DriverVersion
    Startup.ProbeCalled
    Startup.StartCalled
    Startup.Failure
    Hardware.ChipVersion
    Hardware.RfeOption
    Hardware.Epoch
    Hardware.Stage
    Power.CleanPowerDown
    Startup.FrontendReady
''')
POWER = ('CurrentPowerState DevicePowerState DriverPowerState ChildrenPowerState MaxPowerState '
         'CapabilityFlags').split()


def read(*cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True, timeout=6).stdout


def registry(cls):
    data = read('/usr/sbin/ioreg', '-a', '-r', '-c', cls, '-d', '1', '-l', '-w', '0')
    return plistlib.loads(data) if data.strip() else []


def fields(row, keys):
    return {key: row[key] for key in keys if key in row and isinstance(row[key], (bool, int, str))}


def power_snapshot(controller):
    # The display can come back without a completed platform sleep. Keep the
    # kernel timestamps separate from the WLAN and interface power requests.
    result = {'controller': fields(controller.get('IOPowerManagement', {}), POWER)}
    children = registry('RTL8822CSkywalkInterface')
    if len(children) == 1:
        result['interface'] = fields(children[0].get('IOPowerManagement', {}), POWER)
    stamps = read('/usr/sbin/sysctl', '-n', 'kern.sleeptime', 'kern.waketime').splitlines()
    if len(stamps) == 2:
        for key, stamp in zip(('sleep_us', 'wake_us'), stamps):
            match = re.match(rb'[{] sec = ([0-9]+), usec = ([0-9]+) [}]', stamp)
            if match:
                result[key] = int(match[1]) * 1000000 + int(match[2])
    return result


def counters(row):
    result = fields(row, FIELDS)
    for key, fmt in [('Issued', '<4Q'), ('Reclaimed', '<4Q'), ('Pending', '<4I')]:
        raw = row.get(DEBUG_PREFIX + 'Data.TxEpoch.' + key + 'ByAC')
        if raw is None:
            continue
        if not isinstance(raw, bytes) or len(raw) != struct.calcsize(fmt):
            raise ValueError('unexpected per-AC counter layout: ' + key)
        result[key] = dict(zip(('BE', 'BK', 'VI', 'VO'), struct.unpack(fmt, raw)))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--samples', type=int, default=1)
    parser.add_argument('--manifest', type=Path, default=ROOT/'build/target.json')
    args = parser.parse_args()
    if not 1 <= args.samples <= 600:
        parser.error('--samples must be between 1 and 600')
    target = json.loads(args.manifest.read_bytes())
    boot = read('/usr/sbin/sysctl', '-n', 'kern.bootsessionuuid').decode().strip()
    build = read('/usr/sbin/sysctl', '-n', 'kern.osversion').decode().strip()
    modules = read('/usr/bin/kmutil', 'showloaded', '--list-only').decode().splitlines()
    driver = [line for line in modules if BUNDLE + ' (' in line]
    matching = [cfg for cfg, rec in target['configurations'].items() if len(driver) == 1 and
                ('(' + target['version'] + ') ' + rec['uuid']) in driver[0]]
    print(json.dumps(dict(boot=boot, build=build, target=target['build'], driver=driver,
                          matching_profiles=matching,
                          production=any('org.realtekrtl8822c.driver.RealtekRTL8822C (' in l for l in modules),
                          usb_sleep_plugin=any('org.flany.AMDXHCISleepFix (' in l for l in modules))), flush=True)
    if build != target['build'] or len(matching) != 1:
        raise ValueError('no unique loaded driver UUID/version on this product build')
    for n in range(args.samples):
        if n:
            time.sleep(1)
        controllers = registry('RTL8822CSkywalk')
        devices = [row for row in registry('IOPCIDevice') if DEBUG_PREFIX + 'Startup.DriverVersion' in row]
        sample = dict(time=datetime.datetime.now().astimezone().isoformat(), controllers=len(controllers),
                      providers=[fields(row, PROVIDER) for row in devices])
        if len(controllers) == 1:
            sample.update(counters(controllers[0]))
            sample['power'] = power_snapshot(controllers[0])
        print(json.dumps(sample), flush=True)
        if len(controllers) != 1:
            raise ValueError('no unique controller instance')


if __name__ == '__main__':
    try:
        main()
    except (OSError, KeyError, ValueError, plistlib.InvalidFileException, subprocess.SubprocessError) as exc:
        sys.exit(str(exc))
