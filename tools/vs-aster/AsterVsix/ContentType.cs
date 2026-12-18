using System.ComponentModel.Composition;
using Microsoft.VisualStudio.Utilities;

namespace Aster.VisualStudio
{
    // .aster files become their own content type, based on plain code: the TextMate grammar
    // does the coloring, this extension adds the diagnostics.
    internal static class AsterContentType
    {
        [Export]
        [Name("aster")]
        [BaseDefinition("code")]
        internal static ContentTypeDefinition Definition = null;

        [Export]
        [FileExtension(".aster")]
        [ContentType("aster")]
        internal static FileExtensionToContentTypeDefinition FileExtension = null;
    }
}
