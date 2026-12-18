using System;
using System.Collections.Generic;
using System.ComponentModel.Composition;
using System.Diagnostics;
using System.IO;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.VisualStudio.Text;
using Microsoft.VisualStudio.Text.Adornments;
using Microsoft.VisualStudio.Text.Editor;
using Microsoft.VisualStudio.Text.Tagging;
using Microsoft.VisualStudio.Utilities;

namespace Aster.VisualStudio
{
    // One tagger per text buffer: after the document changes it runs
    // `aster check --json <file>` and turns the diagnostics into error squiggles.
    [Export(typeof(IViewTaggerProvider))]
    [ContentType("aster")]
    [TagType(typeof(ErrorTag))]
    internal sealed class AsterErrorTaggerProvider : IViewTaggerProvider
    {
        public ITagger<T> CreateTagger<T>(ITextView textView, ITextBuffer buffer) where T : ITag
        {
            if (buffer != textView.TextBuffer) return null;
            return buffer.Properties.GetOrCreateSingletonProperty(() => new AsterErrorTagger(buffer)) as ITagger<T>;
        }
    }

    internal sealed class AsterErrorTagger : ITagger<ErrorTag>, IDisposable
    {
        private readonly ITextBuffer buffer_;
        private readonly SynchronizationContext context_;
        private readonly Timer timer_;
        private IReadOnlyList<Tuple<int, string>> diagnostics_ = Array.Empty<Tuple<int, string>>();

        public event EventHandler<SnapshotSpanEventArgs> TagsChanged;

        public AsterErrorTagger(ITextBuffer buffer)
        {
            buffer_ = buffer;
            context_ = SynchronizationContext.Current; // the UI thread, to publish on
            timer_ = new Timer(_ => Check(), null, 500, Timeout.Infinite);
            buffer_.Changed += (sender, args) => timer_.Change(500, Timeout.Infinite);
        }

        public IEnumerable<ITagSpan<ErrorTag>> GetTags(NormalizedSnapshotSpanCollection spans)
        {
            var snapshot = spans.Count > 0 ? spans[0].Snapshot : buffer_.CurrentSnapshot;
            foreach (var diagnostic in diagnostics_)
            {
                if (diagnostic.Item1 < 0 || diagnostic.Item1 >= snapshot.LineCount) continue;
                var span = new SnapshotSpan(snapshot, snapshot.GetLineFromLineNumber(diagnostic.Item1).Extent);
                if (spans.Count > 0 && !spans.IntersectsWith(span)) continue;
                yield return new TagSpan<ErrorTag>(span, new ErrorTag(PredefinedErrorTypeNames.CompilerError, diagnostic.Item2));
            }
        }

        private void Check()
        {
            ITextDocument document;
            if (!buffer_.Properties.TryGetProperty(typeof(ITextDocument), out document) ||
                string.IsNullOrEmpty(document.FilePath))
                return;
            var file = document.FilePath;
            var executable = Environment.GetEnvironmentVariable("ASTER_CLI");
            if (string.IsNullOrEmpty(executable)) executable = "aster";
            var found = new List<Tuple<int, string>>();
            try
            {
                var info = new ProcessStartInfo(executable, "check --json \"" + file + "\"")
                {
                    UseShellExecute = false,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    CreateNoWindow = true,
                    WorkingDirectory = Path.GetDirectoryName(file),
                };
                using (var process = Process.Start(info))
                {
                    if (process == null) return;
                    var output = process.StandardOutput.ReadToEnd();
                    process.WaitForExit(10000);
                    var result = new JavaScriptSerializer().Deserialize<Dictionary<string, object>>(output);
                    object entries;
                    if (result != null && result.TryGetValue("diagnostics", out entries) && entries is object[])
                    {
                        foreach (var entry in (object[])entries)
                        {
                            var diagnostic = entry as Dictionary<string, object>;
                            if (diagnostic == null) continue;
                            object line, message;
                            diagnostic.TryGetValue("line", out line);
                            diagnostic.TryGetValue("message", out message);
                            found.Add(Tuple.Create(Convert.ToInt32(line ?? 0) - 1, Convert.ToString(message)));
                        }
                    }
                }
            }
            catch (Exception error)
            {
                found.Add(Tuple.Create(0, "Aster: could not run '" + executable + "' (" + error.Message +
                                              "). Set ASTER_CLI to aster.exe."));
            }
            if (context_ != null) context_.Post(_ => Publish(found), null);
            else Publish(found);
        }

        private void Publish(IReadOnlyList<Tuple<int, string>> diagnostics)
        {
            diagnostics_ = diagnostics;
            var snapshot = buffer_.CurrentSnapshot;
            TagsChanged?.Invoke(this, new SnapshotSpanEventArgs(new SnapshotSpan(snapshot, 0, snapshot.Length)));
        }

        public void Dispose() { timer_.Dispose(); }
    }
}
