// SPDX-License-Identifier: GPL-3.0-or-later
#include "bookmark_server.hpp"

#include "sha256.hpp"

namespace yadt {

static constexpr u64 MostText = 0x40000;

/// Stands for the bookmarks that a page shows, so that an old page cannot undo what changed since.
static std::string stateOf(const std::string& text) { return hex(Sha256::of(text.data(), text.size()).data(), 8); }

static std::string page(const std::string& base, const std::string& text)
{
    return webPage(R"(<style>form input,textarea{font:inherit;box-sizing:border-box;width:100%;margin:.2rem 0 .8rem;padding:.4rem}button{font:inherit;padding:.3rem 1rem}</style>
<h1>Bookmarks on the console</h1><form id="one"><label>Link<input name="link" autocapitalize="off" autocorrect="off" spellcheck="false" placeholder="https://" required autofocus></label>
<label>Name, if you like<input name="name"></label><button>Add</button></form>
<h1>All of them</h1><p>One in each line: the link, a space, and a name if you like.</p>
<textarea id="all" rows="12" autocapitalize="off" autocorrect="off" spellcheck="false">
)" + escapeHtml(text) + R"(</textarea><button id="save">Save the changes</button> <span id="state"></span><script>
let was=")" + stateOf(text) + R"(";
const put=async text=>{state.textContent="Saving";try{const r=await fetch(")" + base + R"(/api/bookmarks?was="+was,{method:"PUT",headers:{"X-YADT":"1"},body:text});
if(!r.ok){state.textContent=await r.text();return false}const a=await r.json();was=a.was;all.value=a.text;state.textContent="Saved on the console.";return true}
catch(e){state.textContent="The console does not answer. Does it still show this address?";return false}};
save.onclick=()=>put(all.value);
one.onsubmit=async e=>{e.preventDefault();const f=one.elements,t=all.value;
if(await put(t+(t&&!t.endsWith("\n")?"\n":"")+f.link.value.trim().replace(/\s/g,"%20")+" "+f.name.value+"\n"))one.reset();else all.value=t}
</script>)");
}

void BookmarkServer::start(Bookmarks& bookmarks, const std::string& code, u16 port)
{
    const auto api = [&bookmarks](const HttpRequest& request, Socket& socket) {
        if (request.path != "/api/bookmarks" || request.method != "PUT")
            throw Error("Unknown request");
        if (request.length > MostText)
            throw Error("These are too many bookmarks");
        std::string text(static_cast<std::size_t>(request.length), 0);
        socket.receive(&text[0], text.size());
        const auto was = request.query.find("was");
        if (was == request.query.end() || was->second != stateOf(bookmarks.text()))
            throw Error("The bookmarks on the console have changed since. Load this page again.");
        bookmarks.setText(text);
        const std::string now = bookmarks.text();
        return "{\"was\":\"" + stateOf(now) + "\",\"text\":" + jsonText(now) + "}";
    };
    http_.start(port, Node::folder("YADT", Nodes()), code, api, false, [&bookmarks](const std::string& base) { return page(base, bookmarks.text()); });
}

} // namespace yadt
