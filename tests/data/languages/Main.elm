module Main exposing (main, view)

import Html exposing (Html, text)

{-| A model.
-}
type alias Model =
    { count : Int }

type Msg
    = Increment
    | Decrement

port send : String -> Cmd msg

update : Msg -> Model -> Model
update msg model =
    case msg of
        Increment ->
            { model | count = model.count + 1 }

        Decrement ->
            { model | count = model.count - 1 }

-- A view.
view : Model -> Html Msg
view model =
    text (String.fromInt model.count)
