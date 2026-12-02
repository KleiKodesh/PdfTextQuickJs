using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace PdfTextQuickJs
{
    /// <summary>
    /// Page text of PDF files through the host's pdf.js (its main module and worker module, given as files),
    /// run in one QuickJS runtime of its own. Use from one thread at a time; <see cref="Cancel"/> may come from any
    /// thread. pdf.js recurses deeply on some files: run on a thread with a large stack (e.g. 64 MB,
    /// <c>new Thread(work, 64 * 1024 * 1024)</c>) and keep <c>maxStackBytes</c> below it.
    /// After <see cref="PdfTextStatus.Cancelled"/> or <see cref="PdfTextStatus.Broken"/> only Dispose is valid.
    /// </summary>
    public sealed class PdfTextExtractor : IDisposable
    {
        public const long DefaultMemoryLimitBytes = 1024L * 1024 * 1024;
        public const long DefaultMaxStackBytes = 48L * 1024 * 1024;

        private readonly ExtractorHandle _handle;

        /// <summary>Creates the runtime and loads the polyfills, pdf.js and the extraction module.</summary>
        /// <exception cref="PdfTextException">pdf.js failed to load (message holds the JS error).</exception>
        public PdfTextExtractor(string pdfMjsPath, string pdfWorkerMjsPath,
                                long memoryLimitBytes = DefaultMemoryLimitBytes, long maxStackBytes = DefaultMaxStackBytes)
        {
            if (pdfMjsPath == null) throw new ArgumentNullException(nameof(pdfMjsPath));
            if (pdfWorkerMjsPath == null) throw new ArgumentNullException(nameof(pdfWorkerMjsPath));
            _handle = Native.pdftext_create((UIntPtr)(ulong)Math.Max(0, memoryLimitBytes), (UIntPtr)(ulong)Math.Max(0, maxStackBytes));
            if (_handle.IsInvalid) throw new OutOfMemoryException("pdftext_create failed");
            int rc;
            unsafe
            {
                fixed (byte* main = Utf8Z(pdfMjsPath))
                fixed (byte* worker = Utf8Z(pdfWorkerMjsPath))
                    rc = Native.pdftext_init(_handle, main, worker);
            }
            if (rc != 0)
            {
                string error = LastError();
                _handle.Dispose();
                throw new PdfTextException((PdfTextStatus)rc, error);
            }
        }

        /// <summary>The native library's version, e.g. "1.0.0 quickjs-ng 0.18.0".</summary>
        public static string NativeVersion
        {
            get { unsafe { return FromUtf8Z(Native.pdftext_version()); } }
        }

        /// <summary>True after a cancel, out-of-memory or stack overflow: the extractor must be replaced.</summary>
        public bool IsBroken { get; private set; }

        /// <summary>
        /// Text of pages 1..maxPages (0: all). Pages whose text failed are null (status OkWithPageErrors,
        /// <see cref="PdfTextResult.PageError"/> holds the first failure).
        /// </summary>
        /// <exception cref="PdfTextException">The document failed (corrupt, encrypted, ...), was cancelled, or the
        /// runtime broke (see <see cref="PdfTextException.Status"/>).</exception>
        public PdfTextResult Extract(byte[] pdf, int maxPages = 0)
        {
            if (pdf == null) throw new ArgumentNullException(nameof(pdf));
            return Extract(pdf, 0, pdf.Length, maxPages);
        }

        public PdfTextResult Extract(byte[] pdf, int offset, int count, int maxPages = 0)
        {
            if (pdf == null) throw new ArgumentNullException(nameof(pdf));
            if (offset < 0 || count < 0 || offset + count > pdf.Length) throw new ArgumentOutOfRangeException(nameof(count));
            if (IsBroken) throw new PdfTextException(PdfTextStatus.Broken, "the extractor is broken; create a new one");
            IntPtr json;
            UIntPtr length;
            int rc;
            unsafe
            {
                fixed (byte* p = pdf)
                    rc = Native.pdftext_extract(_handle, p + offset, (UIntPtr)(uint)count, maxPages, out json, out length);
            }
            var status = (PdfTextStatus)rc;
            string error = LastError();
            if (status == PdfTextStatus.Cancelled || status == PdfTextStatus.Broken) IsBroken = true;
            if (json == IntPtr.Zero)
                throw new PdfTextException(status == PdfTextStatus.Ok ? PdfTextStatus.Error : status, error);
            try
            {
                string?[] pages;
                unsafe { pages = PageJson.Parse((byte*)json, checked((int)(ulong)length)); }
                return new PdfTextResult(pages, status == PdfTextStatus.OkWithPageErrors ? error : null);
            }
            finally
            {
                Native.pdftext_free(json);
            }
        }

        /// <summary>Any thread: stops the running (or next) extraction. The extractor is unusable afterwards.</summary>
        public void Cancel()
        {
            bool added = false;
            try
            {
                _handle.DangerousAddRef(ref added);
                Native.pdftext_cancel(_handle.DangerousGetHandle());
            }
            catch (ObjectDisposedException) { }
            finally
            {
                if (added) _handle.DangerousRelease();
            }
        }

        public void Dispose() => _handle.Dispose();

        private string LastError()
        {
            unsafe { return FromUtf8Z(Native.pdftext_last_error(_handle)); }
        }

        private static byte[] Utf8Z(string s)
        {
            var bytes = new byte[Encoding.UTF8.GetByteCount(s) + 1];
            Encoding.UTF8.GetBytes(s, 0, s.Length, bytes, 0);
            return bytes;
        }

        private static unsafe string FromUtf8Z(byte* p)
        {
            if (p == null) return "";
            int n = 0;
            while (p[n] != 0) n++;
            return Encoding.UTF8.GetString(p, n);
        }

        private sealed class ExtractorHandle : SafeHandle
        {
            public ExtractorHandle() : base(IntPtr.Zero, true) { }
            public override bool IsInvalid => handle == IntPtr.Zero;
            protected override bool ReleaseHandle()
            {
                Native.pdftext_destroy(handle);
                return true;
            }
        }

        private static unsafe class Native
        {
            private const string Lib = "pdftext";

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern ExtractorHandle pdftext_create(UIntPtr memoryLimitBytes, UIntPtr maxStackBytes);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern void pdftext_destroy(IntPtr ex);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern int pdftext_init(ExtractorHandle ex, byte* pdfMjsPath, byte* pdfWorkerMjsPath);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern int pdftext_extract(ExtractorHandle ex, byte* pdf, UIntPtr len, int maxPages, out IntPtr json, out UIntPtr jsonLength);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern void pdftext_free(IntPtr p);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern byte* pdftext_last_error(ExtractorHandle ex);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern void pdftext_cancel(IntPtr ex);

            [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
            public static extern byte* pdftext_version();
        }
    }

    public enum PdfTextStatus
    {
        Ok = 0,
        OkWithPageErrors = 1,
        Error = -1,
        Cancelled = -2,
        Broken = -3,
    }

    public sealed class PdfTextResult
    {
        public PdfTextResult(string?[] pages, string? pageError)
        {
            Pages = pages;
            PageError = pageError;
        }

        /// <summary>Text per page (index 0 = page 1); null for a page whose text failed.</summary>
        public string?[] Pages { get; }

        /// <summary>The first page failure ("page N: Name: message"), or null.</summary>
        public string? PageError { get; }
    }

    public sealed class PdfTextException : Exception
    {
        public PdfTextException(PdfTextStatus status, string message) : base(message) => Status = status;
        public PdfTextStatus Status { get; }
    }

    /// <summary>Parses the native result: a UTF-8 JSON array of strings and nulls (JSON.stringify output).</summary>
    internal static unsafe class PageJson
    {
        public static string?[] Parse(byte* p, int n)
        {
            var pages = new List<string?>();
            int i = Skip(p, n, 0);
            Expect(i < n && p[i] == (byte)'[');
            i = Skip(p, n, i + 1);
            if (i < n && p[i] == (byte)']') return pages.ToArray();
            var sb = new StringBuilder();
            for (;;)
            {
                Expect(i < n);
                if (p[i] == (byte)'n')
                {
                    Expect(i + 4 <= n && p[i + 1] == (byte)'u' && p[i + 2] == (byte)'l' && p[i + 3] == (byte)'l');
                    pages.Add(null);
                    i += 4;
                }
                else
                {
                    Expect(p[i] == (byte)'"');
                    i = ReadString(p, n, i + 1, sb);
                    pages.Add(sb.ToString());
                }
                i = Skip(p, n, i);
                Expect(i < n);
                if (p[i] == (byte)']') break;
                Expect(p[i] == (byte)',');
                i = Skip(p, n, i + 1);
            }
            return pages.ToArray();
        }

        private static int ReadString(byte* p, int n, int i, StringBuilder sb)
        {
            sb.Clear();
            int runStart = i;
            for (;;)
            {
                Expect(i < n);
                byte b = p[i];
                if (b == (byte)'"')
                {
                    if (i > runStart) sb.Append(Encoding.UTF8.GetString(p + runStart, i - runStart));
                    return i + 1;
                }
                if (b != (byte)'\\') { i++; continue; }
                if (i > runStart) sb.Append(Encoding.UTF8.GetString(p + runStart, i - runStart));
                Expect(i + 1 < n);
                byte e = p[i + 1];
                i += 2;
                switch (e)
                {
                    case (byte)'"': sb.Append('"'); break;
                    case (byte)'\\': sb.Append('\\'); break;
                    case (byte)'/': sb.Append('/'); break;
                    case (byte)'b': sb.Append('\b'); break;
                    case (byte)'f': sb.Append('\f'); break;
                    case (byte)'n': sb.Append('\n'); break;
                    case (byte)'r': sb.Append('\r'); break;
                    case (byte)'t': sb.Append('\t'); break;
                    case (byte)'u':
                        Expect(i + 4 <= n);
                        int c = 0;
                        for (int k = 0; k < 4; k++) c = (c << 4) | Hex(p[i + k]);
                        sb.Append((char)c);
                        i += 4;
                        break;
                    default: Expect(false); break;
                }
                runStart = i;
            }
        }

        private static int Hex(byte b)
        {
            if (b >= (byte)'0' && b <= (byte)'9') return b - '0';
            if (b >= (byte)'a' && b <= (byte)'f') return b - 'a' + 10;
            if (b >= (byte)'A' && b <= (byte)'F') return b - 'A' + 10;
            Expect(false);
            return 0;
        }

        private static int Skip(byte* p, int n, int i)
        {
            while (i < n && (p[i] == (byte)' ' || p[i] == (byte)'\n' || p[i] == (byte)'\r' || p[i] == (byte)'\t')) i++;
            return i;
        }

        private static void Expect(bool ok)
        {
            if (!ok) throw new FormatException("pdftext: malformed result JSON");
        }
    }
}
