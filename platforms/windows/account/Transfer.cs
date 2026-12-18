// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Threading;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace ZapIMEAccount
{
    internal sealed class Transfer
    {
        internal static readonly int[] Kinds = { 1, 3, 4, 5 };
        internal static bool Includes(int scope, int kind) { return (scope & (1 << kind)) != 0; }
        internal static int Selection(Map request)
        {
            return (Frames.Flag(request, "words") ? 2 : 0) | (Frames.Flag(request, "phrases") ? 8 : 0)
                | (Frames.Flag(request, "favorites") ? 16 : 0) | (Frames.Flag(request, "clipboard") ? 32 : 0);
        }

        private readonly string device;
        private readonly Func<Map,byte[],Map> data;
        private readonly Func<string,byte[],HttpReply> http;
        private readonly CancellationToken cancel;
        private readonly Action<long,long> progress;
        private readonly List<string> replaced;
        private long done, total;
        internal Transfer(string deviceId, Func<Map,byte[],Map> db, Func<string,byte[],HttpReply> send,
                          CancellationToken cancellation, Action<long,long> report, List<string> replacedDevices = null)
        {
            device = deviceId; data = db; http = send; cancel = cancellation; progress = report;
            replaced = replacedDevices;
        }

        internal static Map Op(string name) { return new Map { {"op",name} }; }
        internal static Map Op(string name, int kind) { return new Map { {"op",name}, {"kind",kind} }; }

        private static void Success(HttpReply reply)
        {
            if (reply.Status != 200) throw new IdentityException("transfer_failed", reply.Status);
        }

        internal long Pull(int kind, long cursor)
        {
            long head = cursor;
            do
            {
                cancel.ThrowIfCancellationRequested();
                var reply = http("/v1/changes/scoped?kind=" + kind + "&after=" +
                                 cursor.ToString(CultureInfo.InvariantCulture) + "&limit=50", null);
                Success(reply);
                var request = Op("pull", kind);
                request["after"] = cursor;
                var verified = data(request, reply.Body);
                long next = Frames.Number(verified, "cursor");
                head = Frames.Number(verified, "head");
                if (next < cursor || next > head || (next == cursor && next < head))
                    throw new DataFailure("invalid_pull_response");
                done += next - cursor;
                total = Math.Max(total, done + (head - next));
                progress(done, total);
                cursor = next;
            } while (cursor < head);
            return cursor;
        }

        internal void Run(int scope)
        {
            if (scope == 0) return;
            var status = data(Op("status"), null);
            foreach (var row in Frames.Rows(status, "kinds"))
                if (Includes(scope, Convert.ToInt32(row["kind"]))) total += Frames.Number(row, "pending");
            progress(0, total);
            foreach (var row in Frames.Rows(status, "kinds"))
            {
                int kind = Convert.ToInt32(row["kind"]);
                if (!Includes(scope, kind)) continue;
                long cursor = Pull(kind, Frames.Number(row, "cursor"));
                bool pushed = false;
                // Bound a round so continued edits cannot starve the next kind.
                for (int i = 0; i < 100; ++i)
                {
                    cancel.ThrowIfCancellationRequested();
                    var stage = Op("stage", kind);
                    stage["device_id"] = device;
                    if (replaced != null && replaced.Count != 0)
                        stage["replaces"] = replaced;
                    var frozen = data(stage, null);
                    string wire = Frames.Text(frozen, "wire");
                    if (wire == "") break;
                    cancel.ThrowIfCancellationRequested();
                    var response = http("/v1/changes", Frames.Utf8.GetBytes(wire));
                    if (response.Status == 409)
                    {
                        // Only authenticated history can reconcile a collision.
                        if (Pull(kind, cursor) == cursor) throw new DataFailure("sync_conflict_stale");
                        pushed = false;
                        break;
                    }
                    Success(response);
                    var ack = Op("ack", kind);
                    ack["device_id"] = device;
                    ack["operation_id"] = frozen["operation_id"];
                    data(ack, response.Body);
                    pushed = true;
                    done++;
                    total = Math.Max(total, done);
                    progress(done, total);
                }
                if (pushed) Pull(kind, cursor);
            }
        }
    }
}
