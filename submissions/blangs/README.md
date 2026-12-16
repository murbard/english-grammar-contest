# XL grammar

This entry builds on the contest's Glide grammar. A passage can contain several sentence starts. A pair of latent states links neighboring starts, allowing the grammar to favor similar registers across a passage while retaining a fallback for less frequent rules.

We estimated sentence-start frequencies from book passages and varied the weights for register, place cues and the strength of the link between sentences. The submitted grammar uses fixed weights. It needs no external files at scoring time.

Tools used include OpenAI Codex, a custom Python and NumPy training pipeline, and the contest's C++ judge. We used a locally corrected judge for development and verified that the unmodified reference judge at da93df4ccf15b022031da6c7084add4348ad3c4b reproduced all 500 public segment results.
