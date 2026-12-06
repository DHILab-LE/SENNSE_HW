#!/usr/bin/env python3
"""
SENNSE microSD report.

Reads the log files written by the firmware in the /sennse folder of the
microSD card and reports, for every acquisition, whether it reached the
server.

    records2_YYYY-MM.csv  one line per acquisition, record version 2 (firmware 0.1.0
                          and later): the v1 columns, then provenance and
                          per-channel columns
    records_YYYY-MM.csv   one line per acquisition, record version 1 (up to 0.0.19)
    delivery_YYYY-MM.csv  one line per delivery event (SENT / DISCARDED)

Both record families are read; the output CSV has the columns of both.

A record is:
    SENT       when at least one SENT event exists for its sequence number;
    DISCARDED  when it left the full transmission queue and was never sent;
    NOT_SENT   otherwise (not transmitted yet, or the sample was not valid
               for transmission).

Usage:
    python sd_report.py <folder>                  summary on the console
    python sd_report.py <folder> -o report.csv    also writes every record
                                                  with its delivery status
    python sd_report.py <folder> --not-sent       lists the records that did
                                                  not reach the server

<folder> is the /sennse folder copied from the card (or the card itself).
Requires Python 3.7 or later, no additional packages.
"""

import argparse
import csv
import glob
import os
import sys


def read_csv_files(folder, prefix):
    rows = []
    for path in sorted(glob.glob(os.path.join(folder, prefix + "*.csv"))):
        with open(path, newline="", encoding="utf-8", errors="replace") as handle:
            for row in csv.DictReader(handle):
                row["_file"] = os.path.basename(path)
                rows.append(row)
    return rows


def sequence_of(row):
    try:
        return int(row.get("sequence", "0") or 0)
    except ValueError:
        return 0


def main():
    parser = argparse.ArgumentParser(description="SENNSE microSD delivery report")
    parser.add_argument("folder", help="the /sennse folder of the microSD card")
    parser.add_argument("-o", "--output", help="CSV file with every record and its delivery status")
    parser.add_argument("--not-sent", action="store_true", help="list the records not delivered")
    args = parser.parse_args()

    records = read_csv_files(args.folder, "records_") + read_csv_files(args.folder, "records2_")
    events = read_csv_files(args.folder, "delivery_")
    if not records:
        print("No records_*.csv or records2_*.csv file found in", args.folder)
        return 1

    sent = {}
    discarded = set()
    for event in events:
        sequence = sequence_of(event)
        if sequence == 0:
            continue
        if event.get("event") == "SENT":
            # The first delivery is kept; a record may be sent again after a
            # session that dropped before the queue was updated.
            sent.setdefault(sequence, event)
        elif event.get("event") == "DISCARDED":
            discarded.add(sequence)

    counts = {"SENT": 0, "DISCARDED": 0, "NOT_SENT": 0}
    transports = {}
    for record in records:
        sequence = sequence_of(record)
        if sequence in sent:
            status = "SENT"
            event = sent[sequence]
            record["delivery_status"] = status
            record["delivery_transport"] = event.get("transport", "")
            record["delivery_timestamp_utc"] = event.get("event_timestamp_utc", "")
            transports[record["delivery_transport"]] = transports.get(record["delivery_transport"], 0) + 1
        else:
            status = "DISCARDED" if sequence in discarded else "NOT_SENT"
            record["delivery_status"] = status
            record["delivery_transport"] = ""
            record["delivery_timestamp_utc"] = ""
        counts[status] += 1

    total = len(records)
    print("Records on the card: %d" % total)
    print("  sent:              %d" % counts["SENT"])
    for transport, count in sorted(transports.items()):
        print("    %-15s %d" % (transport or "-", count))
    print("  not sent:          %d" % (counts["DISCARDED"] + counts["NOT_SENT"]))
    print("    queue full:      %d" % counts["DISCARDED"])
    print("    other:           %d" % counts["NOT_SENT"])
    unknown = sum(1 for record in records if sequence_of(record) == 0)
    if unknown:
        print("  without sequence:  %d (status cannot be determined)" % unknown)

    if args.not_sent:
        print()
        print("sequence,timestamp_utc,status,environmentalValid,file")
        for record in records:
            if record["delivery_status"] != "SENT":
                print("%s,%s,%s,%s,%s" % (record.get("sequence", ""), record.get("timestamp_utc", ""),
                                          record["delivery_status"], record.get("data_environmentalValid", ""),
                                          record["_file"]))

    if args.output:
        # Union of the v1 and v2 columns, in the order they first appear.
        fields = []
        for record in records:
            for name in record.keys():
                if name != "_file" and name not in fields:
                    fields.append(name)
        with open(args.output, "w", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, fieldnames=fields, extrasaction="ignore")
            writer.writeheader()
            writer.writerows(records)
        print()
        print("Report written to", args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
