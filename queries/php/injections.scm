; The text outside <?php ... ?> is HTML, parsed as one document.
((text) @injection.content
  (#set! injection.language "html")
  (#set! injection.combined))

; A heredoc or nowdoc whose label names a language (<<<SQL, <<<HTML) is colored as it.
(heredoc
  value: (heredoc_body) @injection.content
  end_tag: (heredoc_end) @injection.language)

(nowdoc
  value: (nowdoc_body) @injection.content
  end_tag: (heredoc_end) @injection.language)
